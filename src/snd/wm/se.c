/*
 * This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * se.c - the sound effect slots of the Wave Master library
 *        (inc/bgi/snd/wavemaster.h): a BW file already in memory is
 *        decoded whole at load and played from its samples
 */
#include "wm_internal.h"

static uint32_t SeLoadStatus(int slot)
{
	if(!Wm_Running())
		return WM_E_NOT_RUNNING;
	if((uint32_t)slot >= (uint32_t)Wm_SeSlotCount())
		return WM_E_BAD_CHANNEL;
	return 0;
}

uint32_t Wm_SeBeginLoad(int slot, uint32_t* generation)
{
	uint32_t res;
	Wm_Lock();
	res = SeLoadStatus(slot);
	*generation = gWmGeneration;
	Wm_Unlock();
	return res;
}

/* Decode private bytes into a private stream. This can run on the loader. */
uint32_t Wm_SePrepare(WmStream_t** stream, const void* bwFile, uint32_t size, int fadeInMs, double gain, double rate)
{
	const BwHeader_t* hdr = (const BwHeader_t*)bwFile;
	WmStream_t* s;
	int err;

	*stream = NULL;
	if(size < sizeof *hdr || memcmp(hdr->magic, "bw  ", 4) != 0 ||
		hdr->headerSize < sizeof *hdr || hdr->headerSize > size || hdr->dataSize > size - hdr->headerSize)
		return WM_E_NOT_BW;
	s = WmStream_Open(WmSource_FromMemory(bwFile, hdr->headerSize + hdr->dataSize), gain, 1, &err);
	if(!s)
		return err == WM_STREAM_ERR_DECODER ? WM_E_LOAD_FAILED : WM_E_NOT_BW;
	WmStream_FadeIn(s, (uint32_t)fadeInMs);
	if(rate != 1.0)
		WmStream_TimeStretch(s, rate);
	*stream = s;
	return 0;
}

/* Replace the slot with a stopped voice, keeping its master and aux levels. */
uint32_t Wm_SeFinishLoad(int slot, uint32_t generation, WmStream_t* s, uint32_t result)
{
	WmStream_t* retired = s;
	uint32_t res;
	Wm_Lock();
	res = generation == gWmGeneration ? SeLoadStatus(slot) : WM_E_NOT_RUNNING;
	if(!res)
		res = result;
	if(!res)
	{
		WmRecord_t* r = &gSe[slot];
		retired = r->voice->stream;
		r->voice->stream = NULL; // release the retired samples after unlocking
		Voice_Attach(r->voice, s);
		r->stream = s;
		r->fadeVol.active = 0;
		r->volume = 0x80;
		r->fadeLevel = 0x80;
		r->fade.active = 0;
		r->active = 1;
		Voice_SetVolume(r->voice, Record_Level(r));
	}
	Wm_Unlock();
	WmStream_Close(retired);
	return res;
}

uint32_t Wm_SeLoad(int slot, const void* bwFile, int fadeInMs, double gain, double rate)
{
	WmStream_t* stream;
	uint32_t generation;
	uint32_t res = Wm_SeBeginLoad(slot, &generation);
	if(res)
		return res;
	res = Wm_SePrepare(&stream, bwFile, UINT32_MAX, fadeInMs, gain, rate);
	return Wm_SeFinishLoad(slot, generation, stream, res);
}

// drop the slot's sound; 0, 0x14 not running, 0x15 bad slot (an empty slot is not an error)
int Wm_SeUnload(int slot)
{
	int res = 0;
	Wm_Lock();
	if(!Wm_Running())
		res = WM_E_NOT_RUNNING;
	else if((uint32_t)slot >= (uint32_t)Wm_SeSlotCount())
		res = WM_E_BAD_CHANNEL;
	else
	{
		Voice_Detach(gSe[slot].voice);
		gSe[slot].stream = NULL;
		gSe[slot].active = 0;
	}
	Wm_Unlock();
	return res;
}

// pan 0 .. 0x80 -> (pan - 0x40) * 2 for the voice (no clamping for effects, unlike the music side)
static void Se_SetPan(Voice_t* v, int pan)
{
	Voice_SetPan(v, BGI_Ftol((double)(pan - 0x40) * 0.015625 * 128.0));
}

/* start the slot's sound from the beginning at `volume` (0 .. 0x80, the
 * record's channel volume) and `pan` (0 .. 0x80, 0x40 centred); a
 * running fade-out is cancelled.  0, or the check's code. */
int Wm_SePlay(int slot, int volume, int pan)
{
	int res;
	Wm_Lock();
	res = Wm_SeCheck(slot);
	if(res == 0)
	{
		WmRecord_t* r = &gSe[slot];
		Se_SetPan(r->voice, pan);
		r->volume = volume;
		r->fade.active = 0;
		r->fadeLevel = 0x80;
		Voice_Stop(r->voice);
		Voice_Play(r->voice, Record_Level(r));
	}
	Wm_Unlock();
	return res;
}

// stop the slot's sound and rewind it; 0, or the check's code
int Wm_SeStop(int slot)
{
	int res;
	Wm_Lock();
	res = Wm_SeCheck(slot);
	if(res == 0)
		Voice_Stop(gSe[slot].voice);
	Wm_Unlock();
	return res;
}

// the slot's master volume (clamped to 0x80), applied at once; 0, 0x14 not running, 0x15 bad slot
int Wm_SeSetMasterVolume(int slot, uint32_t vol)
{
	int res = 0;
	Wm_Lock();
	if(!Wm_Running())
		res = WM_E_NOT_RUNNING;
	else if((uint32_t)slot >= (uint32_t)Wm_SeSlotCount())
		res = WM_E_BAD_CHANNEL;
	else
	{
		if(vol > 0x80)
			vol = 0x80;
		gSe[slot].master = (int32_t)vol;
		Voice_SetVolume(gSe[slot].voice, Record_Level(&gSe[slot]));
	}
	Wm_Unlock();
	return res;
}

/* the slot's own volume ("A0 2C", 1.588 on; clamped to 0x80), applied at
 * once and kept when the slot is loaded again; 0, 0x14 not running, 0x15
 * bad slot */
int Wm_SeSetChannelVolume(int slot, uint32_t vol)
{
	int res = 0;
	Wm_Lock();
	if(!Wm_Running())
		res = WM_E_NOT_RUNNING;
	else if((uint32_t)slot >= (uint32_t)Wm_SeSlotCount())
		res = WM_E_BAD_CHANNEL;
	else
	{
		gSe[slot].aux = (int32_t)(vol > 0x80 ? 0x80 : vol);
		Voice_SetVolume(gSe[slot].voice, Record_Level(&gSe[slot]));
	}
	Wm_Unlock();
	return res;
}

// fade the slot's fade level from where it is to silence over `ms`; 0, or the check's code
int Wm_SeFadeOut(int slot, int ms)
{
	int res;
	Wm_Lock();
	res = Wm_SeCheck(slot);
	if(res == 0)
		Fade_Start(&gSe[slot].fade, OS_TicksMs(), ms, gSe[slot].fadeLevel, 0);
	Wm_Unlock();
	return res;
}
