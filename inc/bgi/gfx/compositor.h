/*
 * This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * compositor.h - the compositor and the worker pool it paints with;
 * implemented in src/gfx/compositor.c.  See compositor.md.
 *
 * The compositor keeps the display objects sorted by key, collects dirty
 * rectangles without overlaps, and repaints them band by band through
 * DispObj_DrawClipped().  The original hands the bands to a small thread
 * pool; this implementation runs the pool callback on the calling thread,
 * which paints exactly the same pixels because bands never overlap and
 * banding is disabled whenever an object reads what others painted.
 * The graphics manager owns one compositor for the screen; a window owns
 * another for its sub-sprites.
 */
#ifndef BGI_GFX_COMPOSITOR_H_
#define BGI_GFX_COMPOSITOR_H_

#include "bgi/gfx/dispobj.h"

// ---- worker pool -------------------------------------------------------------
typedef int (*PoolFn_t)(void* arg); // returns 0 when there is no more work

#define POOL_THREADS_MAX 32 // the threads of a pool at most, the caller's included

typedef struct WorkerPool
{
	int threads; // the threads that take jobs: the caller's and the helpers started (1: nothing to lock)
	PoolFn_t fn; // the job callback
	void* arg;
	int running; // inside WorkerPool_Run, on more than one thread
	/* The helpers run on OsThread_t threads, and are started only where the OS
	 * layer has threads and events (OS_EventCreate returns one).  A back end
	 * without them - the WebAssembly build - keeps `threads = 1` and paints
	 * exactly the pixels it painted before. */
	void* lock;                         // OsLock_t*: the job queue, the tickets and the counters
	void* wake;                         // OsEvent_t: a helper may take a ticket, or is to end
	void* done;                         // OsEvent_t: the last helper of a run has finished
	void* helper[POOL_THREADS_MAX - 1]; // OsThread_t*
	int helpers;
	int tickets; // helpers that are still to join this run
	int busy;    // helpers that have not finished it
	int quit;
	unsigned runGen; // bumped at every run: a helper counts itself once per run
	/* P1 instrumentation, read by WorkerPool_LastRun: what the last run did,
	 * split between the caller's thread and the helpers.  A job is one call of
	 * the callback that returned 1. */
	int lastJobs;
	int lastCallerJobs;
	int lastHelperJobs;
	int lastHelpersUsed;
	int lastHelpers;
} WorkerPool_t;

WorkerPool_t* WorkerPool_New(int threads);
void WorkerPool_Delete(WorkerPool_t* p);
void WorkerPool_SetCallback(WorkerPool_t* p, PoolFn_t fn, void* arg);
void WorkerPool_Run(WorkerPool_t* p, int parallel, int jobs); // `jobs` bounds how many helpers are woken
int WorkerPool_Lock(WorkerPool_t* p);                         // 1 if a lock was taken (none on one thread)
void WorkerPool_Unlock(WorkerPool_t* p, int locked);
/* P1 instrumentation: the counts of the run that ended last; every pointer may
 * be NULL.  `helpersUsed` counts the helpers that finished at least one job. */
void WorkerPool_LastRun(const WorkerPool_t* p, int* jobs, int* callerJobs, int* helperJobs, int* helpersUsed);

// ---- compositor --------------------------------------------------------------
typedef struct ObjNode // one listed object
{
	uint32_t key; // sort key at insertion time
	int32_t unused04;
	DispObj_t* obj;
	struct ObjNode* next;
} ObjNode_t;

typedef struct DirtyNode // one dirty rectangle; the list never holds two that overlap
{
	Rect_t r;
	uint32_t minKey; // lowest key that dirtied it
	struct DirtyNode* next;
} DirtyNode_t;

typedef struct BandJob // one band of a dirty rectangle, painted by one worker call
{
	Rect_t r;
	uint32_t minKey;
} BandJob_t;

typedef enum CompositorFrameStatus {
	COMPOSITOR_FRAME_READY,
	COMPOSITOR_FRAME_CANVAS,
	COMPOSITOR_FRAME_SCREEN_EFFECT,
	COMPOSITOR_FRAME_OBJECT,
	COMPOSITOR_FRAME_BITMAP,
	COMPOSITOR_FRAME_BASE,
	COMPOSITOR_FRAME_CAPACITY,
	COMPOSITOR_FRAME_STATUS_COUNT
} CompositorFrameStatus_t;

typedef struct Compositor
{
	ObjNode_t* objects; // ascending by key
	int32_t objectCount;
	DirtyNode_t* dirty;
	int32_t dirtyCount;
	int32_t maxDirty;    // more than this many: a full redraw instead
	uint32_t drawLimit;  // priority << 20 ("90 09"): objects below it are not drawn
	int32_t fullRedraw;  // paint the whole screen next time
	int32_t bgType;      // current background type (some forbid banding)
	ScreenBmp_t* screen; // the back buffer + screen rect
	uint32_t bandPixels; // pixel budget per band
	int32_t jobCount;    // the band jobs of the frame being painted
	BandJob_t* jobs;
	int32_t nextJob; // the next job a worker takes
	WorkerPool_t* pool;
	int32_t ownsPool; // the pool is private and freed with the compositor
	/* P1: paint the bands on the pool's helpers.  `parallel` stays 0 unless
	 * Compositor_SetParallel turns it on, so a build that does not ask for it
	 * keeps the serial path and its exact pixels.  Below `bandThreshold` dirty
	 * pixels the frame is one job on the caller's thread anyway, because
	 * waking helpers costs more than the bands save. */
	int32_t parallel;
	int32_t bandThreshold;
#ifdef BGI_ANDROID
	int frameProbe;
	unsigned frameProbeSamples;
	unsigned frameProbeCounts[COMPOSITOR_FRAME_STATUS_COUNT];
	unsigned compareCooldown;
#endif
} Compositor_t;

enum { COMPOSITOR_FRAME_MAX_DRAWS = 8 };

typedef struct CompositorDraw {
	Rect_t src, dst;              // inclusive bitmap and canvas rectangles
	int slot, generation, mode; // source bitmap identity and pixel format
	int effect, level;           // effect and effective transparency
	uint64_t revision;           // bitmap content revision at capture time
} CompositorDraw_t;

typedef struct CompositorFrame {
	BmpMgr_t* bitmaps;
	int width, height, count;
	CompositorDraw_t draws[COMPOSITOR_FRAME_MAX_DRAWS];
} CompositorFrame_t;

/* Capture the ordered commands for a complete frame on the engine thread.
 * A rejected frame has count zero. A successful frame can be replayed
 * independently of the previous canvas; capture never draws or advances the engine.
 * Consume or copy its bitmaps before the current graphics manager is destroyed. */
CompositorFrameStatus_t Compositor_CaptureFrame(Compositor_t* c, CompositorFrame_t* frame);
/* Resolve a command's source while the manager is active. Returns zero if the
 * bitmap has changed since capture. The descriptor is borrowed, like GetInfo. */
int Compositor_FrameBitmap(const CompositorFrame_t* frame, int index, Bmp_t* bitmap);

#ifdef BGI_ANDROID
typedef enum CompositorCompareResult {
	COMPOSITOR_COMPARE_STOP,
	COMPOSITOR_COMPARE_CONTINUE,
	COMPOSITOR_COMPARE_RETRY
} CompositorCompareResult_t;

/* Test observer runs after the CPU paint and before object notifications. */
typedef CompositorCompareResult_t (*CompositorCompareFn_t)(const CompositorFrame_t*, const Bmp_t*);
void Compositor_SetCompareObserver(CompositorCompareFn_t observer);
#endif

void Compositor_Ctor(Compositor_t* c, int maxDirty, ScreenBmp_t* screen, uint32_t bandPixels, WorkerPool_t* sharedPool);
void Compositor_Dtor(Compositor_t* c);
void Compositor_RemoveAll(Compositor_t* c);
void Compositor_Add(Compositor_t* c, DispObj_t* o);
int Compositor_Remove(Compositor_t* c, DispObj_t* o); // 1 if found
int Compositor_Resort(Compositor_t* c, DispObj_t* o); // after a key change; 1 if found
// `r` is clipped to the screen in place; `minKey` the key of the object that dirtied it
void Compositor_AddDirty(Compositor_t* c, uint32_t minKey, Rect_t* r);
void Compositor_ClearDirty(Compositor_t* c);
void Compositor_InvalidateAll(Compositor_t* c);
void Compositor_SetDrawLimit(Compositor_t* c, int prio); // "90 09"
void Compositor_SetBgType(Compositor_t* c, int type);
/* P1: paint the bands on the pool's helpers (0, the default, keeps the serial
 * path the engine shipped with).  A frame that cannot be banded, or that has
 * fewer than `bandThreshold` dirty pixels, stays on the caller's thread. */
void Compositor_SetParallel(Compositor_t* c, int on);
void Compositor_SetBandThreshold(Compositor_t* c, int32_t pixels);
void Compositor_Snapshot(Compositor_t* c, const Bmp_t* dst, int prio); // "90 05": the objects up to `prio` into dst
void Compositor_SnapshotOffset(Compositor_t* c, const Bmp_t* dst, int x, int y, int prio); // "91 05"
int Compositor_CanBand(Compositor_t* c);                               // 0 while something reads the screen
void Compositor_RenderAll(Compositor_t* c);                            // the whole screen
int Compositor_Render(Compositor_t* c, Rect_t* outRects);              // one frame; the repainted rectangles' count, -1 = everything
void Compositor_NotifyAll(Compositor_t* c, uint32_t what, int a, int b);
int Compositor_SplitBands(Compositor_t* c, Rect_t* outOrNull, const Rect_t* r); // band count (and the bands)

// does any effector show? Defined with the effector class.
int Effector_AnyVisible(void);

#endif // BGI_GFX_COMPOSITOR_H_
