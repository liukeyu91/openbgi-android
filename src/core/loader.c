/*
 * This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * loader.c - the background loader and its file cache (inc/bgi/file.h)
 *
 * The original runs a second thread (priority THREAD_PRIORITY_HIGHEST)
 * that drains two job queues: whole-file loads (LoadFile into a buffer the
 * script owns) and sound-effect loads (into a sound slot).  A job carries
 * a pointer to a status word the script polls through the wait objects of
 * "90 .." / "A0 ..": 0 while a file job is pending, the loaded size (or
 * -1) when done; -1 while a sound job is pending, then 0 or an error code.
 *
 * Generic reads and script-memory sound loads run inline. File-backed
 * effects and large CBG images can decode on workers.
 */
#include "bgi/file.h"
#include "bgi/sound.h"
#include "bgi/snd/bw.h"
#include "bgi/snd/wavemaster.h"
#include "bgi/error.h"
#include "bgi/sys.h"
#include "bgi/codec.h"
#if defined(BGI_POSIX) && !defined(BGI_WASM)
#include "bgi/os_posix.h"
#endif
#ifdef BGI_ANDROID
#include "bgi/crash.h"
#include <sys/system_properties.h>
#endif

static int gLoaderRun; // between Loader_Start and Loader_Stop
static int gBitmapPrefetch;

struct SeLoadJob
{
	OsThread_t* worker;
	const void* data;
	WmStream_t* stream;
	uint32_t size, result, generation, done;
	int slot, fadeInMs, began;
	double gain, rate;
};

/* Accessed by the engine thread. Other waits retry when this job retires. */
static SeLoadJob_t* gSeJob;

/* A file job ("90 10", "90 F4"): the caller owns *buf, and *status is
 * its byte count or -1 when the load failed. */
void Loader_QueueFile(uint32_t* status, uint8_t** buf, const char* arc, const char* name)
{
	BgiTryFrame_t frame;
	*status = 0;
	if(BGI_TRY(frame))
	{
		uint32_t r = LoadFileAlloc(buf, arc, name);
		BGI_END_TRY(frame);
		*status = r ? r : 0xffffffffu;
	}
	else
	{
		*status = 0xffffffffu;
	}
}

static uint32_t SeLoadStatus(uint32_t result)
{
	switch(result)
	{
		case 0:
		case 20: return 0;
		case 14: return 0x80000001u;
		case 18: return 0x80000002u;
		default: return 0x8fffffffu;
	}
}

/* A0 28 may point into mutable script memory. Consume it on this thread. */
void Loader_QueueSe(uint32_t* status, int slot, const void* desc, int fadeInMs, double gain, double rate)
{
	BgiTryFrame_t frame;
	*status = 0xffffffffu;
	if(BGI_TRY(frame))
	{
		uint32_t r = Sound_LoadSe(slot, desc, fadeInMs, gain, rate);
		BGI_END_TRY(frame);
		*status = SeLoadStatus(r);
	}
	else
	{
		*status = 0x8fffffffu;
	}
}

static void DecodeSe(void* context)
{
	SeLoadJob_t* job = context;
#ifdef BGI_ANDROID
	OsAndroid_CrashThread();
#endif
	job->result = Wm_SePrepare(&job->stream, job->data, job->size, job->fadeInMs, job->gain, job->rate);
	__atomic_store_n(&job->done, 1, __ATOMIC_RELEASE);
}

SeLoadJob_t* Loader_StartSe(int slot, const void* data, uint32_t size, int fadeInMs, double gain, double rate)
{
	SeLoadJob_t* job;
	if(gSeJob)
		return NULL;
	job = BGI_Calloc(sizeof *job);
	gSeJob = job;
	job->data = data;
	job->size = size;
	job->slot = slot;
	job->fadeInMs = fadeInMs;
	job->gain = gain;
	job->rate = rate;
	job->result = Wm_SeBeginLoad(slot, &job->generation);
	job->began = job->result == 0;
	if(job->began)
	{
		if(gLoaderRun)
			job->worker = OS_ThreadStart(DecodeSe, job, OS_PRIO_NORMAL);
		if(!job->worker)
			DecodeSe(job);
	}
	else
		job->done = 1;
	return job;
}

int Loader_PollSe(SeLoadJob_t** pending, uint32_t* status)
{
	SeLoadJob_t* job = *pending;
	uint32_t result;
	if(!__atomic_load_n(&job->done, __ATOMIC_ACQUIRE))
		return 0;
	result = job->result;
	if(job->began)
	{
		result = Wm_SeFinishLoad(job->slot, job->generation, job->stream, result);
		job->stream = NULL;
	}
	if(job->size >= SE_DESC_SIZE && (uint32_t)job->slot < SE_SLOTS && (!job->began || result != 20))
		Sound_SetSeDescriptor(job->slot, job->data, job->rate);
	*status = SeLoadStatus(result);
	Loader_DestroySe(job);
	*pending = NULL;
	return 1;
}

void Loader_DestroySe(SeLoadJob_t* job)
{
	if(!job)
		return;
	OS_ThreadJoin(job->worker);
	WmStream_Close(job->stream);
	gSeJob = NULL;
	BGI_Free(job);
}

// part of Engine_Init: the original starts the loader thread here
void Loader_Start(void)
{
	const char* prefetch = getenv("BGI_PREFETCH");
	gBitmapPrefetch = !prefetch || strcmp(prefetch, "0");
#ifdef BGI_ANDROID
	char property[PROP_VALUE_MAX];
	if(__system_property_get("debug.openbgi.resource_prefetch", property))
		gBitmapPrefetch = strcmp(property, "0") != 0;
	BGI_CbgCacheSetLimit(64u * 1024u * 1024u);
#else
	BGI_CbgCacheSetLimit(0); // initialise its lock before any decoder workers
#endif
	gLoaderRun = 1;
}

// part of Engine_Shutdown: the original stops the thread and waits for it
void Loader_Stop(void)
{
	BGI_CbgCacheSetLimit(0);
	gLoaderRun = 0;
#if defined(BGI_POSIX) && !defined(BGI_WASM)
	OsPosix_LogDiscReads();
	OsPosix_ClearDiscCache();
#endif
}

int Loader_IsRunning(void)
{
	return gLoaderRun;
}

int Loader_BitmapPrefetchEnabled(void)
{
	return gLoaderRun && gBitmapPrefetch;
}

void Loader_InvalidatePrefetch(void)
{
	BGI_CbgCacheClear();
#if defined(BGI_POSIX) && !defined(BGI_WASM)
	OsPosix_ClearDiscCache();
#endif
}

//  --- the file cache of the loader ("90 03") --------------------

// drop the cache (also part of Gfx_Destroy)
void Loader_FreeCache(void)
{
	if(gFileCache)
		FileCache_Delete(gFileCache);
	gFileCache = NULL;
}

// "90 03": replace the cache by one of `capacity` bytes, or by none for 0
void Loader_SetCacheSize(uint32_t capacity)
{
	Loader_FreeCache();
	if(capacity > 0)
		gFileCache = FileCache_New(capacity);
}

// FileCache_Add on the loader's cache; 0 when there is none
int Loader_CacheAdd(const char* arc, const char* name, const void* data, uint32_t size)
{
	if(!gFileCache)
		return 0;
	return FileCache_Add(gFileCache, arc, name, data, size);
}

// FileCache_Lookup on the loader's cache; 0 when there is none
int Loader_CacheLookup(void* dst, uint32_t* size, const char* arc, const char* name)
{
	if(!gFileCache)
		return 0;
	return FileCache_Lookup(gFileCache, dst, size, arc, name);
}
