/*
 * This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * P5.1 execution coverage. No game resources, OS fonts or platform window.
 * Each profile change rebuilds the VM tables and creates a fresh thread.
 * The real main/family dispatchers execute the otherwise-static handlers.
 * 8060 covers validation failures only; successful window/fullscreen changes
 * and physical audio output still require the platform integration tests.
 */
#include "bgi/vm.h"
#include "bgi/version.h"
#include "bgi/error.h"
#include "bgi/os.h"
#include "bgi/display.h"
#include "bgi/gfx.h"
#include "bgi/panel.h"
#include "bgi/gfx/gfxmgr.h"
#include "bgi/gfx/bmpmgr.h"
#include "bgi/gfx/bmpops.h"
#include "bgi/gfx/font.h"
#include "bgi/gfx/text.h"
#include "bgi/sound.h"
#include "bgi/snd/bw.h"
#include "bgi/snd/wavemaster.h"
#include <stdio.h>

static int failures, checks, audioSkipped;
static Thread_t* thread;
#define SENTINEL 0x13572468u
#define CHECK(c) do { ++checks; if(!(c)) { \
    printf("FAIL %d: %s\n", __LINE__, #c); ++failures; } } while(0)

static uint32_t Ptr(uint32_t offset) { return VM_TAG_DATA | offset; }

/* Returns 1 for the engine's script exception, 0 for normal completion.
 * ResolvePtr uses this profile's data tag; no hardcoded 0x08000000 pointer.
 * Two bytes suffice because we dispatch exactly one family instruction.
 */
static int Call(int family, int op, const uint32_t* args, int count, int pushed)
{
    BgiTryFrame_t frame;
    int i, rc;
    thread->sp = 0;
    thread->code[0] = (uint8_t)family;
    thread->code[1] = (uint8_t)op;
    thread->codeUsed = 2;
    Thread_SetIP(thread, 0);
    Thread_SetFP(thread, 0);
    Thread_Push(thread, SENTINEL);
    for(i = 0; i < count; ++i) Thread_Push(thread, args[i]);
    if(BGI_TRY(frame))
    {
        uint8_t opcode = Thread_FetchOp(thread);
        CHECK(vm_optable_main[opcode] != NULL);
        rc = vm_optable_main[opcode](thread);
        BGI_END_TRY(frame);
        CHECK(rc == 0);
        CHECK(thread->sp == (uint32_t)(1 + pushed));
        CHECK(thread->stack[0] == SENTINEL);
        return 0;
    }
    CHECK(frame.value == BGI_SCRIPT_ERROR_VALUE);
    return 1;
}
static uint32_t Result(void) { return thread->stack[thread->sp - 1]; }

/* Seed one already-cached glyph and matching font entry. FontCache_Open finds
 * it by the same face/size/width/bold tuple as BmpOp_FontOpen. Every painted
 * character is A, so FontRaster_Glyph hits this cache and never calls the OS.
 * Ownership is transferred to BmpMgr's normal font-cache destructor.
 */
static void SyntheticFont(void)
{
    FontEntry_t* entry = BGI_Calloc(sizeof *entry);
    FontRaster_t* raster = FontRaster_New();
    BGI_Free(raster->pool);
    raster->pool = BGI_Calloc(16 * 8);
    memset(raster->pool, 255, 16 * 8);
    raster->size = raster->glyphW = raster->renderW = 8;
    raster->widthPct = 100;
    raster->cellW = 16;
    raster->cellBytes = 128;
    raster->used = raster->capacity = 1;
    memset(raster->slots, 0, sizeof *raster->slots);
    raster->slots[0].g = (Glyph_t){'A', 0, raster->pool, 0, 0, 3, 7};
    raster->lru = raster->slots;
    entry->handle = 1;
    strncpy(entry->name, FontNameByNo(0), sizeof entry->name - 1);
    entry->size = 8;
    entry->widthPct = 100;
    entry->font = raster;
    gBmpMgr->fonts->entries = entry;
}

static void TestText(const EngineProfile_t* profile)
{
    uint32_t args[21] = {0, 0, 0, 0, 0xffffff, 0, 0, 0xffffff,
                         0, 8, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    uint32_t query[2], token, record;
    int32_t got[4];
    RichChar_t nodes[3] = {{0}};
    RichState_t rich = {0};
    strcpy((char*)thread->data + 0x100, "A\nA");
    thread->data[0x120] = 0;
    args[3] = Ptr(0x100); args[6] = Ptr(0x120);
    CHECK(!Call(0x92, 0x9c, args, 21, 1));
    token = Result();
    if(profile->richTextMetrics)
    {
        CHECK(token != 0);
        query[0] = 0; query[1] = token;
        CHECK(!Call(0x92, 0x94, query, 2, 1) && Result() == 2);
        CHECK(!Call(0x92, 0x94, query, 2, 1) && Result() == 2);
        memset(thread->data + 0x200, 0xa5, 16);
        query[0] = Ptr(0x204);
        CHECK(!Call(0x92, 0x94, query, 2, 1) && Result() == 2);
        memcpy(got, thread->data + 0x200, sizeof got);
        CHECK((uint32_t)got[0] == 0xa5a5a5a5u && got[1] == 8 && got[2] == 8 && (uint32_t)got[3] == 0xa5a5a5a5u);
        query[0] = 0;
        CHECK(!Call(0x92, 0x94, query, 2, 1) && Result() == 0);
    }
    else CHECK(token == 2);

    /* Independently exercise nonuniform metrics, including same-line max,
     * fallback line height, nondestructive count query and consuming copy. */
    rich.head = nodes;
    nodes[0].next = &nodes[1]; nodes[1].next = &nodes[2];
    nodes[0].emHeight = 12; nodes[1].emHeight = 17;
    nodes[2].y = 24; nodes[2].emHeight = 23;
    TextMetrics_Capture(&rich, 3, 8, 0);
    record = TextMetrics_Save();
    query[0] = 0; query[1] = record;
    CHECK(!Call(0x92, 0x94, query, 2, 1) && Result() == 3);
    query[0] = Ptr(0x200);
    CHECK(!Call(0x92, 0x94, query, 2, 1) && Result() == 3);
    memcpy(got, thread->data + 0x200, 12);
    CHECK(got[0] == 17 && got[1] == 23 && got[2] == 8);
    CHECK(TextMetrics_Take(NULL, record) == 0);

    gTextLastPos[0] = 19; gTextLastPos[1] = 23;
    gTextLastColour = 0x345678;
    query[profile->textLayoutQueryReversed ? 0 : 1] = Ptr(0x200);
    query[profile->textLayoutQueryReversed ? 1 : 0] = 0x100;
    memset(thread->data + 0x200, 0xa5, 12);
    CHECK(!Call(0x92, 0x9b, query, 2, 0));
    memcpy(got, thread->data + 0x200, 12);
    CHECK(got[0] == 19 && got[1] == 23 && (uint32_t)got[2] == 0xa5a5a5a5u);
    query[profile->textLayoutQueryReversed ? 1 : 0] = 0x101;
    CHECK(!Call(0x92, 0x9b, query, 2, 0));
    memcpy(got, thread->data + 0x200, 8);
    CHECK(got[0] == 0x345678 && got[1] == 23);
    query[profile->textLayoutQueryReversed ? 1 : 0] = 0x102;
    CHECK(Call(0x92, 0x9b, query, 2, 0));

    args[0] = 3; /* valid slot number, absent bitmap: deterministic error */
    CHECK(Call(0x92, 0x9c, args, 21, 1));
}

static void TestSprite(const EngineProfile_t* profile)
{
    uint32_t sprite = Gfx_SpriteCreate(gGfx);
    uint32_t args[] = {Ptr(0x200), sprite, 0x10};
    int32_t out = 0x12345678;
    CHECK(sprite != 0);
    CHECK(Gfx_ObjGetParam(gGfx, sprite, 0x10, &out) == (profile->spriteBitmapQuery ? 0 : 5));
    CHECK(out == (profile->spriteBitmapQuery ? -1 : 0x12345678));
    CHECK(Gfx_SpriteSet(gGfx, sprite, 0, 0, 0, 0, 0x100, 0) == 0);
    memcpy(thread->data + 0x200, &(int32_t){0x12345678}, 4);
    CHECK(Call(0x91, 0x38, args, 3, 0) == !profile->spriteBitmapQuery);
    memcpy(&out, thread->data + 0x200, 4);
    CHECK(out == (profile->spriteBitmapQuery ? 0 : 0x12345678));
    CHECK(Gfx_SpriteDelete(gGfx, sprite));
}

static void TestDisplay(const EngineProfile_t* profile)
{
    int count = profile->screenModes == 16 ? 16 : 8;
    uint32_t args[] = {(uint32_t)(count - 1), 123, 77};
    CHECK(Display_ModeCount() == count);
    CHECK(gScreenWidths[8] == (count == 16 ? 1920 : 0));
    CHECK(!Call(0x81, 0x60, args, 3, 1) && Result() == 0);
    CHECK(gScreenWidths[count - 1] == 123 && gScreenHeights[count - 1] == 77);
    args[0] = count;
    CHECK(!Call(0x81, 0x60, args, 3, 1) && Result() == 1);
    args[0] = UINT32_MAX;
    CHECK(!Call(0x81, 0x60, args, 3, 1) && Result() == 1);
    args[0] = 0; args[1] = 0;
    CHECK(!Call(0x81, 0x60, args, 3, 1) && Result() == 2);
    args[0] = count; args[1] = 1; args[2] = 0;
    CHECK(Call(0x80, 0x60, args, 3, 0));
    args[0] = UINT32_MAX;
    CHECK(Call(0x80, 0x60, args, 3, 0));
    args[0] = 0; args[1] = 2;
    CHECK(Call(0x80, 0x60, args, 3, 0));
    CHECK(CanFullscreen(-1) == 0 && CanFullscreen(count - 1) == 0 && CanFullscreen(count) == 0);
    gSizeIndex = count;
    CHECK(!Call(0x80, 0x6f, NULL, 0, 1) && Result() == 0);
    gSizeIndex = 0;
    Display_InitSizeTable();
}

static int SeAccepted(uint32_t slot)
{
    BgiTryFrame_t frame;
    if(BGI_TRY(frame))
    {
        CheckSeSlot(slot, thread);
        BGI_END_TRY(frame);
        return 1;
    }
    CHECK(frame.value == BGI_SCRIPT_ERROR_VALUE);
    return 0;
}

static void TestSound(const EngineProfile_t* profile)
{
    uint8_t file[0x40 + 882] = {0};
    uint32_t header = 0x40, bytes = 882, frames = 441, rate = 44100, channels = 1, codec = BW_CODEC_PCM;
    uint32_t slots[] = {0, 63, 64, 78, 127, 128, UINT32_MAX};
    int count = profile->seSlots == 128 ? 128 : 64;
    int init;
    Sound_ClearTable();
    CHECK(Wm_SeSlotCount() == count);
    for(size_t i = 0; i < BGI_COUNTOF(slots); ++i)
    {
        uint32_t args[] = {slots[i], 0x80, 0x40};
        int accepted = slots[i] < (uint32_t)count;
        CHECK(SeAccepted(slots[i]) == accepted);
        CHECK(Call(0xa0, 0x24, args, 3, 1) == !accepted);
        CHECK(Call(0xa0, 0x25, args, 1, 0) == !accepted);
    }
    memcpy(file, &header, 4); memcpy(file + 4, "bw  ", 4);
    memcpy(file + 8, &bytes, 4); memcpy(file + 12, &frames, 4);
    memcpy(file + 16, &rate, 4); memcpy(file + 20, &channels, 4);
    memcpy(file + 0x30, &codec, 4);
    init = Wm_Init();
    if(init == 5)
    {
        ++audioSkipped;
        puts("  SKIP Wm playback/stop: audio backend unavailable (5)");
        CHECK(Wm_SePlay(count - 1, 0x80, 0x40) == 0x14);
        CHECK(Wm_SeStop(count - 1) == 0x14);
        Wm_Shutdown();
        return;
    }
    CHECK(init == 0);
    CHECK(Wm_StartTimer() == 0);
    for(size_t i = 0; i < BGI_COUNTOF(slots); ++i)
    {
        int slot = (int)slots[i];
        int accepted = slots[i] < (uint32_t)count;
        CHECK(Wm_SePlay(slot, 0x80, 0x40) == (accepted ? 0x13 : 0x15));
        CHECK(Wm_SeStop(slot) == (accepted ? 0x13 : 0x15));
        CHECK(Wm_SeLoad(slot, file, 0, 1.0, 1.0) == (uint32_t)(accepted ? 0 : 0x15));
        if(accepted)
        {
            uint32_t args[] = {slots[i], 0x80, 0x40};
            Sound_SetSeDescriptor(slot, file, 1.0);
            CHECK(Wm_SePlay(slot, 0x80, 0x40) == 0);
            CHECK(Wm_SeStop(slot) == 0);
            CHECK(!Call(0xa0, 0x24, args, 3, 1) && Result() == 10);
            CHECK(!Call(0xa0, 0x25, args, 1, 0));
            CHECK(Wm_SeUnload(slot) == 0);
        }
    }
    CHECK(Wm_StopTimer() == 0);
    CHECK(Wm_Shutdown() == 0);
}

static void RunProfile(const EngineProfile_t* profile)
{
    printf("caps %s display=%d metrics=%d reverse=%d sprite=%d se=%d\n", profile->name,
        profile->screenModes, profile->richTextMetrics, profile->textLayoutQueryReversed,
        profile->spriteBitmapQuery, profile->seSlots);
    gEngine = profile;
    Vm_TablesInit();
    thread = Thread_New(64, 256, 1024);
    CHECK(thread && thread->valid);
    Display_InitSizeTable();
    Gfx_Create(0x1000, 1);
    Gfx_SetupScreen(gGfx, 64, 32, PM_RGB32, 0, 0, 0, 0);
    CHECK(BmpMgr_Create(gBmpMgr, 0, 64, 32, PM_RGB32));
    SyntheticFont();
    TextMetrics_Clear();
    TestText(profile);
    TestSprite(profile);
    TestDisplay(profile);
    TestSound(profile);
    TextMetrics_Clear();
    Gfx_Destroy();
    CHECK(!gGfx && !gDispGfx && !gTextGfx && !gPanelGfx && !gWorkerPool);
    CHECK(!gBmpMgr && !gGfxBmpMgr && !gDispBmpMgr && !gTextBmpMgr && !gPanelBmpMgr);
    {
        Bmp_t back = {0};
        back.w = 1;
        Gfx_GetBackBmp(&back);
        CHECK(!back.pixels && !back.w && !back.h && !back.pitch && !back.mode && !back.bpp);
    }
    // A second teardown must not free the stale worker-pool pointer.
    Gfx_Destroy();
    Thread_Delete(thread);
    thread = NULL;
}

int main(void)
{
    const EngineProfile_t* previous = gEngine;
    const char* names[] = {"1.659", "1.659.8"};
    setenv("BGI_MSGBOX_STDERR", "1", 1);
    OS_Init();
    Engine_ResetGames();
    CHECK(Engine_SelectProfile("1.616"));
    const EngineProfile_t* legacy = gEngine;
    CHECK(Engine_ApplyCapabilities(0, 0, 0x180) && gEngine == legacy);
    CHECK(Engine_SelectProfile("1.659"));
    const EngineProfile_t* baseProfile = gEngine;
    CHECK(!Engine_ApplyCapabilities(32, 0, 0));
    CHECK(!Engine_ApplyCapabilities(0, CAP_SE, 0));
    CHECK(!Engine_ApplyCapabilities(CAP_DISPLAY, 0, 0x180));
    CHECK(!Engine_ApplyCapabilities(0, 0, 0x10000));
    CHECK(!Engine_ApplyCapabilities(0, 0, 0x80));
    CHECK(Engine_ApplyCapabilities(0, 0, 0) && gEngine == baseProfile);
    CHECK(Engine_ApplyCapabilities(0, 0, 0x180));
    CHECK(gEngine->screenModes == 16 && !gEngine->seSlots && !gEngine->richTextMetrics &&
        !gEngine->textLayoutQueryReversed && !gEngine->spriteBitmapQuery);
    CHECK(gEngine->bootCode == baseProfile->bootCode && gEngine->bootData == baseProfile->bootData &&
        gEngine->tagShift == baseProfile->tagShift && gEngine->gen == baseProfile->gen);
    RunProfile(gEngine);
    CHECK(Engine_SelectProfile("1.659") && gEngine == baseProfile && !gEngine->screenModes);
    CHECK(Engine_ApplyCapabilities(CAP_SE | CAP_LAYOUT, CAP_SE, 0x100));
    CHECK(gEngine->screenModes == 16 && gEngine->seSlots == 128 && !gEngine->textLayoutQueryReversed);
    for(size_t base = 0; base < BGI_COUNTOF(names); ++base)
    {
        EngineProfile_t original;
        CHECK(Engine_SelectProfile(names[base]));
        original = *gEngine;
        for(int axis = 0; axis < 6; ++axis)
        {
            unsigned mask = axis ? 1u << (axis - 1) : 0;
            /* Ordinary: enable exactly one axis. HD: preserve all the other
             * built-in capabilities and disable exactly one axis. */
            CHECK(Engine_SelectProfile(names[base]));
            CHECK(Engine_ApplyCapabilities(mask, base ? 0 : mask, 0));
            CHECK(gEngine->screenModes == (axis == 1 ? (base ? 0 : 16) : original.screenModes));
            CHECK(gEngine->seSlots == (axis == 2 ? (base ? 0 : 128) : original.seSlots));
            CHECK(gEngine->richTextMetrics == (axis == 3 ? !base : original.richTextMetrics));
            CHECK(gEngine->textLayoutQueryReversed == (axis == 4 ? !base : original.textLayoutQueryReversed));
            CHECK(gEngine->spriteBitmapQuery == (axis == 5 ? !base : original.spriteBitmapQuery));
            RunProfile(gEngine);
            gEngine = previous;
        }
        RunProfile(&original); /* also preserve the built-in all-capability contract */
        gEngine = previous;
    }
    gEngine = previous;
    Vm_TablesInit();
    OS_Shutdown();
    printf("profile caps: %d checks, %d failures, %d audio scenarios skipped\n", checks, failures, audioSkipped);
    return failures ? 1 : 0;
}
