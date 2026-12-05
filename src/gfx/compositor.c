/*
 * This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * compositor.c - the compositor: the display objects sorted by key, the
 * overlap-free list of dirty rectangles and the band renderer that repaints
 * them, plus the worker pool it paints with.  Interface
 * in inc/bgi/gfx/compositor.h.
 *
 * Objects report the rectangles they change through Compositor_AddDirty
 * (via DispObj_Invalidate).  Once per frame the graphics manager calls
 * Compositor_Render: the dirty rectangles are cut into horizontal bands of
 * about `bandPixels` pixels, and for every band each object's draw method
 * is called in ascending key order through DispObj_DrawClipped.  A full
 * redraw (Compositor_InvalidateAll, or too many dirty rectangles) paints
 * the whole screen instead.  Banding is given up whenever an object reads
 * what the others painted (an effector, or a background type that
 * processes the screen): the frame is then painted as one job.
 */
#include "bgi/gfx/compositor.h"
#include "bgi/gfx/background.h"
#include "bgi/gfx/bmpmgr.h"
#include "bgi/gfx/sprite.h"
#include "bgi/os.h" // OS_Lock/OS_Thread/OS_Event: the pool's helpers

#ifdef BGI_ANDROID
#include <stdio.h>
#include "../os/android/android_internal.h"

static CompositorCompareFn_t gCompareObserver;

void Compositor_SetCompareObserver(CompositorCompareFn_t observer)
{
	gCompareObserver = observer;
}

static void LogFrameProbe(Compositor_t* c)
{
	if(c->frameProbeSamples == 0)
		return;
	const unsigned* counts = c->frameProbeCounts;
	char line[224];
	snprintf(line, sizeof line,
		"Frame probe: samples=%u ready=%u canvas=%u screen_effect=%u object=%u bitmap=%u base=%u capacity=%u",
		c->frameProbeSamples, counts[COMPOSITOR_FRAME_READY], counts[COMPOSITOR_FRAME_CANVAS],
		counts[COMPOSITOR_FRAME_SCREEN_EFFECT], counts[COMPOSITOR_FRAME_OBJECT], counts[COMPOSITOR_FRAME_BITMAP],
		counts[COMPOSITOR_FRAME_BASE], counts[COMPOSITOR_FRAME_CAPACITY]);
	OsAndroid_Log(line);
	memset(c->frameProbeCounts, 0, sizeof c->frameProbeCounts);
	c->frameProbeSamples = 0;
}
#endif

// ========================================================================
// worker pool
// ========================================================================

/* The helpers sleep on `wake` until a run hands out tickets, take one, call
 * the job callback until it returns 0 - as the caller does meanwhile - and say
 * so on `done`.  A run hands out as many tickets as it has jobs to share, so a
 * frame of two bands wakes one helper and not fifteen.  Where the OS layer has
 * no threads or no events (the WebAssembly build) no helper is started and
 * `threads` stays 1: the caller consumes the same queue alone, exactly as the
 * engine did before P1. */
static void WorkerPool_Helper(void* arg)
{
	WorkerPool_t* p = (WorkerPool_t*)arg;
	OsLock_t* lock = (OsLock_t*)p->lock;
	unsigned seenGen = 0; // the run this helper has already counted itself in
	OS_LockEnter(lock);
	for(;;)
	{
		PoolFn_t fn;
		void* a;
		int jobs = 0;
		while(!p->quit && !p->tickets)
			OS_EventWait((OsEvent_t*)p->wake, lock);
		if(p->quit)
			break;
		p->tickets--;
		// P1 instrumentation: one helper, one tally per run
		if(seenGen != p->runGen)
		{
			seenGen = p->runGen;
			p->lastHelpersUsed++;
		}
		fn = p->fn;
		a = p->arg;
		OS_LockLeave(lock);
		while(fn(a))
			jobs++;
		OS_LockEnter(lock);
		p->lastHelperJobs += jobs; // under the lock: the caller adds its own at the end
		if(--p->busy == 0)
			OS_EventSignal((OsEvent_t*)p->done);
	}
	OS_LockLeave(lock);
}

WorkerPool_t* WorkerPool_New(int threads)
{
	WorkerPool_t* p;
	if(threads < 1)
		threads = 1;
	if(threads > POOL_THREADS_MAX)
		threads = POOL_THREADS_MAX;
	p = (WorkerPool_t*)BGI_Alloc(sizeof *p);
	memset(p, 0, sizeof *p);
	p->threads = 1; // until a helper has really started
	if(threads < 2)
		return p;
	p->lock = OS_LockCreate();
	p->wake = OS_EventCreate();
	p->done = OS_EventCreate();
	if(!p->lock || !p->wake || !p->done)
	{
		// no threads or no events on this back end: one thread, as before
		OS_EventDestroy((OsEvent_t*)p->done);
		OS_EventDestroy((OsEvent_t*)p->wake);
		OS_LockDestroy((OsLock_t*)p->lock);
		p->lock = p->wake = p->done = NULL;
		return p;
	}
	while(p->helpers < threads - 1)
	{
		OsThread_t* h = OS_ThreadStart(WorkerPool_Helper, p, OS_PRIO_NORMAL);
		if(!h)
			break; // fewer threads than asked for: run with what started
		p->helper[p->helpers++] = h;
	}
	p->threads = 1 + p->helpers;
	return p;
}

void WorkerPool_Delete(WorkerPool_t* p)
{
	int i;
	if(!p)
		return;
	if(p->helpers)
	{
		OsLock_t* lock = (OsLock_t*)p->lock;
		OS_LockEnter(lock);
		p->quit = 1;
		OS_EventSignalAll((OsEvent_t*)p->wake);
		OS_LockLeave(lock);
		for(i = 0; i < p->helpers; i++)
			OS_ThreadJoin((OsThread_t*)p->helper[i]);
	}
	OS_EventDestroy((OsEvent_t*)p->done);
	OS_EventDestroy((OsEvent_t*)p->wake);
	OS_LockDestroy((OsLock_t*)p->lock);
	BGI_Free(p);
}

void WorkerPool_SetCallback(WorkerPool_t* p, PoolFn_t fn, void* arg)
{
	p->fn = fn;
	p->arg = arg;
}

/* Run the callback until it returns 0, as the original does: the caller and
 * every helper it woke take jobs from the same queue until it is empty.  The
 * caller consumes its share and then waits on `done`, so the run ends only
 * when the last helper has come back; jobs never overlap, so any split of the
 * queue paints the same pixels.  `jobs` bounds the helpers woken: a run of two
 * jobs wakes one. */
void WorkerPool_Run(WorkerPool_t* p, int parallel, int jobs)
{
	OsLock_t* lock;
	int share, caller = 0;
	if(!p->fn)
		return;
	if(!parallel || p->helpers <= 0 || jobs <= 1)
	{
		while(p->fn(p->arg))
			caller++;
		// P1 instrumentation: the caller's thread alone
		p->lastJobs = caller;
		p->lastCallerJobs = caller;
		p->lastHelperJobs = 0;
		p->lastHelpersUsed = 0;
		p->lastHelpers = 0;
		return;
	}
	lock = (OsLock_t*)p->lock;
	share = jobs - 1 < p->helpers ? jobs - 1 : p->helpers;
	OS_LockEnter(lock);
	p->running = 1;
	p->tickets = share;
	p->busy = share;
	p->runGen++; // a new generation, so every helper counts itself once
	p->lastJobs = 0;
	p->lastCallerJobs = 0;
	p->lastHelperJobs = 0;
	p->lastHelpersUsed = 0;
	p->lastHelpers = share;
	if(share == p->helpers)
		OS_EventSignalAll((OsEvent_t*)p->wake);
	else
		for(; share > 0; share--)
			OS_EventSignal((OsEvent_t*)p->wake);
	OS_LockLeave(lock);
	while(p->fn(p->arg))
		caller++;
	OS_LockEnter(lock);
	while(p->busy)
		OS_EventWait((OsEvent_t*)p->done, lock);
	p->lastCallerJobs = caller;
	p->lastJobs = caller + p->lastHelperJobs;
	p->running = 0;
	OS_LockLeave(lock);
}

/* P1 instrumentation: the counts of the run that ended last.  `helpersUsed`
 * differs from `lastHelpers` when a run had fewer jobs than tickets or a
 * helper was slow to wake. */
void WorkerPool_LastRun(const WorkerPool_t* p, int* jobs, int* callerJobs, int* helperJobs, int* helpersUsed)
{
	if(jobs)
		*jobs = p->lastJobs;
	if(callerJobs)
		*callerJobs = p->lastCallerJobs;
	if(helperJobs)
		*helperJobs = p->lastHelperJobs;
	if(helpersUsed)
		*helpersUsed = p->lastHelpersUsed;
}

// take the job-queue lock; returns whether one was taken (nothing to lock on one thread)
int WorkerPool_Lock(WorkerPool_t* p)
{
	if(p->threads <= 1 || !p->running)
		return 0;
	OS_LockEnter((OsLock_t*)p->lock);
	return 1;
}

void WorkerPool_Unlock(WorkerPool_t* p, int locked)
{
	if(locked)
		OS_LockLeave((OsLock_t*)p->lock);
}

// ========================================================================
// life cycle
// ========================================================================

/* `maxDirty` dirty rectangles are kept before a full redraw is requested
 * instead; `screen` is the back buffer with its rectangle; `bandPixels`
 * the pixel budget of one band; `sharedPool` a pool to paint with, or NULL
 * for a private single-threaded one. */
void Compositor_Ctor(Compositor_t* c, int maxDirty, ScreenBmp_t* screen, uint32_t bandPixels, WorkerPool_t* sharedPool)
{
	c->maxDirty = maxDirty;
	c->screen = screen;
	c->bandPixels = bandPixels;
	if(sharedPool)
	{
		c->pool = sharedPool;
		c->ownsPool = 0;
	}
	else
	{
		c->pool = WorkerPool_New(1);
		c->ownsPool = 1;
	}
	c->objects = NULL;
	c->objectCount = 0;
	c->dirty = NULL;
	c->dirtyCount = 0;
	// P1 off by default: the serial path the engine shipped with (Compositor_SetParallel)
	c->parallel = 0;
	c->bandThreshold = 0x8000; // 32768 dirty pixels: below that, one job on the caller
#ifdef BGI_ANDROID
	c->frameProbe = 0;
	c->frameProbeSamples = 0;
	memset(c->frameProbeCounts, 0, sizeof c->frameProbeCounts);
	c->compareCooldown = 0;
#endif
	Compositor_ClearDirty(c);
	Compositor_SetDrawLimit(c, 0);
	Compositor_SetBgType(c, 0);
	Compositor_InvalidateAll(c);
	c->jobCount = 0;
	c->jobs = NULL;
	c->nextJob = 0;
}

// the objects are unlisted, not destroyed
void Compositor_Dtor(Compositor_t* c)
{
#ifdef BGI_ANDROID
	LogFrameProbe(c);
#endif
	Compositor_RemoveAll(c);
	if(c->ownsPool && c->pool)
		WorkerPool_Delete(c->pool);
}

void Compositor_RemoveAll(Compositor_t* c)
{
	while(c->objects)
		Compositor_Remove(c, c->objects->obj);
	Compositor_ClearDirty(c);
}

// ========================================================================
// object list
// ========================================================================

// insert at the place its current sort key gives it; the key is recorded in the node
void Compositor_Add(Compositor_t* c, DispObj_t* o)
{
	uint32_t key = o->vt->sortKey(o);
	ObjNode_t **link = &c->objects, *n;
	while(*link && (*link)->key <= key) // equal keys: the newcomer goes on top
		link = &(*link)->next;
	n = (ObjNode_t*)BGI_Alloc(sizeof *n);
	n->key = key;
	n->unused04 = 0;
	n->obj = o;
	n->next = *link;
	*link = n;
	c->objectCount++;
}

// 1 if the object was listed
int Compositor_Remove(Compositor_t* c, DispObj_t* o)
{
	ObjNode_t **link, *n;
	for(link = &c->objects; (n = *link) != NULL; link = &n->next)
	{
		if(n->obj == o)
		{
			*link = n->next;
			BGI_Free(n);
			c->objectCount--;
			return 1;
		}
	}
	return 0;
}

// after the object's priority or depth changed: remove and re-insert; 0 if it was not listed
int Compositor_Resort(Compositor_t* c, DispObj_t* o)
{
	if(!Compositor_Remove(c, o))
		return 0;
	Compositor_Add(c, o);
	return 1;
}

// call every object's notify method (0xF0000000 after each rendered frame)
void Compositor_NotifyAll(Compositor_t* c, uint32_t what, int a, int b)
{
	ObjNode_t* n;
	for(n = c->objects; n; n = n->next)
		n->obj->vt->notify(n->obj, what, a, b);
}

// ========================================================================
// dirty rectangles
// ========================================================================

// drop every dirty rectangle and the full-redraw request
void Compositor_ClearDirty(Compositor_t* c)
{
	DirtyNode_t* d = c->dirty;
	while(d)
	{
		DirtyNode_t* next = d->next;
		BGI_Free(d);
		d = next;
	}
	c->dirty = NULL;
	c->dirtyCount = 0;
	c->fullRedraw = 0;
}

// the next render paints the whole screen
void Compositor_InvalidateAll(Compositor_t* c)
{
	c->fullRedraw = 1;
}

// "90 09": objects whose key is below priority `p` are not drawn (backgrounds always are)
void Compositor_SetDrawLimit(Compositor_t* c, int p)
{
	c->drawLimit = (uint32_t)p << 20;
}

// the current background type, which decides whether banding is possible
void Compositor_SetBgType(Compositor_t* c, int type)
{
	c->bgType = type;
}

/* P1: let the pool's helpers paint the bands.  Off by default, so a build that
 * does not ask for it keeps the serial path and its exact pixels; the pool
 * still decides per frame (see Compositor_Render). */
void Compositor_SetParallel(Compositor_t* c, int on)
{
	c->parallel = on ? 1 : 0;
}

// P1: below this many dirty pixels a frame is one job on the caller's thread
void Compositor_SetBandThreshold(Compositor_t* c, int32_t pixels)
{
	c->bandThreshold = pixels < 0 ? 0 : pixels;
}

static inline int32_t Imin(int32_t a, int32_t b)
{
	return a < b ? a : b;
}

static inline int32_t Imax(int32_t a, int32_t b)
{
	return a > b ? a : b;
}

static inline uint32_t Umin(uint32_t a, uint32_t b)
{
	return a < b ? a : b;
}

static inline uint32_t RectArea(const Rect_t* r)
{
	return (uint32_t)(r->b - r->t + 1) * (uint32_t)(r->r - r->l + 1);
}

/* Insert `r` (clipped to the screen in place; nothing happens when it lies
 * outside) into the dirty list so that no two rectangles overlap.
 * `minKey` is the sort key of the object that dirtied it; a merged
 * rectangle keeps the lowest.  For every existing rectangle N that the new
 * rectangle R meets:
 *   - R inside N: nothing to do.
 *   - the bounding box U of the two costs little (area(U) <= larger +
 *     smaller / 2) or both span the same rows: N is replaced by U.
 *   - R's rows lie within N's rows: R grows to the horizontal union, N is
 *     cut (or split) around R's rows, and the scan continues.
 *   - N's rows lie within R's rows: N is replaced by the horizontal union
 *     over its rows; R's rows above and below are inserted separately.
 *   - partial row overlap: whichever rectangle is horizontally inside the
 *     other is trimmed to its non-overlapping rows; when neither is, the
 *     overlapping rows become the union and both remainders are inserted.
 * Replacements and remainders go through this function again, so the
 * invariant holds after every call.  A full list requests a full redraw
 * instead. */
void Compositor_AddDirty(Compositor_t* c, uint32_t minKey, Rect_t* r)
{
	Rect_t R, U;
	DirtyNode_t **link, *n;

	if(c->dirtyCount >= c->maxDirty)
	{
		Compositor_InvalidateAll(c);
		return;
	}
	if(!Rect_Clip(r, &c->screen->screen))
		return;
	R = *r;

	for(link = &c->dirty; (n = *link) != NULL; link = &n->next)
	{
		Rect_t* N = &n->r;
		uint32_t areaU, areaN, areaR, limit, key;

		if(!Rect_Intersects(&R, N))
			continue;
		if(Rect_Inside(&R, N))
			return;

		U.l = Imin(R.l, N->l);
		U.r = Imax(R.r, N->r);
		U.t = Imin(R.t, N->t);
		U.b = Imax(R.b, N->b);
		areaU = RectArea(&U);
		areaN = RectArea(N);
		areaR = RectArea(&R);
		limit = areaN <= areaR ? areaR + areaN / 2 : areaN + areaR / 2;

		if(areaU <= limit || (R.t == N->t && R.b == N->b))
		{
			// merge both into the bounding box
			key = Umin(minKey, n->minKey);
			*link = n->next;
			c->dirtyCount--;
			Compositor_AddDirty(c, key, &U);
			BGI_Free(n);
			return;
		}

		if(R.t >= N->t && R.b <= N->b)
		{
			// R's rows inside N's rows: R takes the horizontal union, N
			// gives up those rows
			if(R.l > N->l)
				R.l = N->l;
			if(R.r < N->r)
				R.r = N->r;
			if(N->t < R.t)
			{
				if(R.b < N->b)
				{ // N is split around R
					U.l = N->l;
					U.r = N->r;
					U.t = R.b + 1;
					U.b = N->b;
					N->b = R.t - 1;
					Compositor_AddDirty(c, n->minKey, &U);
				}
				else
				{
					N->b = R.t - 1;
				}
			}
			else
			{
				N->t = R.b + 1;
			}
		}
		else if(N->t >= R.t && N->b <= R.b)
		{
			// N's rows inside R's rows
			*link = n->next;
			c->dirtyCount--;
			U.t = N->t;
			U.b = N->b;
			key = Umin(minKey, n->minKey);
			Compositor_AddDirty(c, key, &U); // the union over N's rows
			U.l = R.l;
			U.r = R.r;
			if(R.t < N->t)
			{
				U.t = R.t;
				U.b = N->t - 1;
				Compositor_AddDirty(c, minKey, &U); // R above N
			}
			if(N->b < R.b)
			{
				U.t = N->b + 1;
				U.b = R.b;
				Compositor_AddDirty(c, minKey, &U); // R below N
			}
			BGI_Free(n);
			return;
		}
		else if(R.l >= N->l && R.r <= N->r)
		{
			// partial rows, R horizontally inside N: keep R's free rows
			if(R.t < N->t)
				R.b = N->t - 1;
			else
				R.t = N->b + 1;
		}
		else if(R.l <= N->l && N->r <= R.r)
		{
			// partial rows, N horizontally inside R: trim N
			if(R.t < N->t)
				N->t = R.b + 1;
			else
				N->b = R.t - 1;
		}
		else
		{
			// partial rows, neither inside the other: the shared rows
			// become the union, the two remainders are re-inserted.  (The
			// original reads N's key after the first re-insertion, which
			// may already have freed N; the key is taken beforehand.)
			uint32_t nKey = n->minKey;
			if(R.t < N->t)
			{
				U.t = N->t;
				U.b = R.b;
				N->t = R.b + 1;
				R.b = U.t - 1;
			}
			else
			{
				U.t = R.t;
				U.b = N->b;
				N->b = R.t - 1;
				R.t = U.b + 1;
			}
			Compositor_AddDirty(c, minKey, &R);
			Compositor_AddDirty(c, Umin(minKey, nKey), &U);
			return;
		}
		if(n->minKey < minKey)
			minKey = n->minKey;
	}

	n = (DirtyNode_t*)BGI_Alloc(sizeof *n);
	n->r = R;
	n->minKey = minKey;
	n->next = c->dirty;
	c->dirty = n;
	c->dirtyCount++;
}

// ========================================================================
// rendering
// ========================================================================

/* Cut `r` into horizontal bands of about bandPixels pixels (at least one
 * row each); returns the number of bands and, when `out` is given, writes
 * them there. */
int Compositor_SplitBands(Compositor_t* c, Rect_t* out, const Rect_t* r)
{
	uint32_t w = (uint32_t)(r->r - r->l + 1);
	uint32_t rows = c->bandPixels / w;
	int32_t h = r->b - r->t + 1, n, i, y = r->t;
	if(rows == 0)
		rows = 1;
	n = (int32_t)(((int64_t)h + (int64_t)rows - 1) / (int64_t)rows);
	if(out && n > 0)
	{
		for(i = 0; i < n; i++)
		{
			int32_t take = h < (int32_t)rows ? h : (int32_t)rows;
			out[i].l = r->l;
			out[i].r = r->r;
			out[i].t = y;
			out[i].b = y + take - 1;
			y += take;
			h -= take;
		}
	}
	return n;
}

/* Whether the frame may be painted in bands: not while the background is
 * of a type that reads the screen around each pixel (6 displacement, 7
 * gradient, 9 stretched view, 10 zoom, 11 mosaic) and not while an
 * effector is visible. */
int Compositor_CanBand(Compositor_t* c)
{
	int t = c->bgType;
	if(t == 6 || t == 7 || t == 9 || t == 10 || t == 11)
		return 0;
	return !Effector_AnyVisible();
}

static int ObeysDrawLimit(const Compositor_t* c, DispObj_t* o)
{
	return o->classOrder == 0 || o->vt->sortKey(o) >= c->drawLimit;
}

CompositorFrameStatus_t Compositor_CaptureFrame(Compositor_t* c, CompositorFrame_t* frame)
{
	BmpMgr_t* manager = gDispBmpMgr;
	const Bmp_t* canvas = &c->screen->bmp;
	const Rect_t* screen = &c->screen->screen;
	int count = 0;
	frame->count = 0;
	if(!manager || canvas->mode != PM_RGB32 || canvas->w <= 0 || canvas->h <= 0 ||
		screen->l != 0 || screen->t != 0 || screen->r != canvas->w - 1 || screen->b != canvas->h - 1)
		return COMPOSITOR_FRAME_CANVAS;
	if(!Compositor_CanBand(c))
		return COMPOSITOR_FRAME_SCREEN_EFFECT;

	for(const ObjNode_t* node = c->objects; node; node = node->next)
	{
		DispObj_t* o = node->obj;
		if(!ObeysDrawLimit(c, o) || !o->vt->isVisible(o))
			continue;
		Rect_t dst;
		o->vt->screenRect(o, &dst);
		if(!Rect_Clip(&dst, screen))
			continue;
		if(o->owner || o->children)
			return COMPOSITOR_FRAME_OBJECT;

		int slot, generation, effect, level;
		if(o->vt == &Bg1_Vtbl.base)
		{
			const Bg1_t* bg = (const Bg1_t*)o;
			if(!bg->bg.mode)
				return COMPOSITOR_FRAME_BASE;
			slot = bg->bmp;
			generation = bg->gen;
			effect = 0x80;
			level = 0;
		}
		else if(o->vt == &Sprite_Vtbl)
		{
			const Sprite_t* sprite = (const Sprite_t*)o;
			effect = DispObj_GetEffect(o);
			level = DispObj_EffectiveLevel(o);
			if(sprite->mode != 0 || sprite->maskOn || sprite->maskObj ||
				(effect != 0x80 && effect != 0 && effect != 0x01 && effect != 0x20) ||
				level < 0 || level > 256)
				return COMPOSITOR_FRAME_OBJECT;
			slot = sprite->bmp1;
			generation = sprite->gen1;
		}
		else
			return COMPOSITOR_FRAME_OBJECT;

		Bmp_t bitmap;
		if(!BmpMgr_GetInfo(manager, &bitmap, slot) || BmpMgr_Generation(manager, slot) != generation)
		{
			// A missing sprite draws nothing. A missing background clears to black.
			if(o->vt == &Sprite_Vtbl)
				continue;
			return COMPOSITOR_FRAME_BITMAP;
		}
		if(bitmap.mode != PM_ARGB32 && !(bitmap.mode == PM_RGB32 && effect == 0x80))
			return COMPOSITOR_FRAME_BITMAP;
		if(count == 0 && (effect != 0x80 || !Rect_Inside(screen, &dst)))
			return COMPOSITOR_FRAME_BASE;

		Rect_t src = dst;
		DispObj_ToLocal(o, &src);
		if(src.l < 0 || src.t < 0 || src.r >= bitmap.w || src.b >= bitmap.h)
			return COMPOSITOR_FRAME_BITMAP;
		if(count == COMPOSITOR_FRAME_MAX_DRAWS)
			return COMPOSITOR_FRAME_CAPACITY;
		frame->draws[count++] = (CompositorDraw_t){
			.src = src, .dst = dst, .slot = slot, .generation = generation, .mode = bitmap.mode,
			.effect = effect, .level = level, .revision = BmpMgr_ContentRevision(manager, slot)};
	}
	frame->bitmaps = manager;
	frame->width = canvas->w;
	frame->height = canvas->h;
	frame->count = count;
	return count != 0 ? COMPOSITOR_FRAME_READY : COMPOSITOR_FRAME_BASE;
}

int Compositor_FrameBitmap(const CompositorFrame_t* frame, int index, Bmp_t* bitmap)
{
	if(index < 0 || index >= frame->count || !frame->bitmaps || frame->bitmaps != gDispBmpMgr)
		return 0;
	const CompositorDraw_t* draw = &frame->draws[index];
	BmpMgr_t* manager = frame->bitmaps;
	return BmpMgr_ContentRevision(manager, draw->slot) == draw->revision &&
		BmpMgr_Generation(manager, draw->slot) == draw->generation &&
		BmpMgr_GetInfo(manager, bitmap, draw->slot);
}

/* The pool callback: take the next band job and paint every object into
 * it, in key order; objects below the draw limit are skipped unless they
 * are backgrounds (class order 0).  Returns 0 when the queue is empty. */
static int Compositor_Worker(void* arg)
{
	Compositor_t* c = (Compositor_t*)arg;
	BandJob_t job;
	ObjNode_t* n;
	int got = 0, locked = WorkerPool_Lock(c->pool);
	if(c->nextJob < c->jobCount)
	{
		job = c->jobs[c->nextJob++];
		got = 1;
	}
	WorkerPool_Unlock(c->pool, locked);
	if(!got)
		return 0;
	for(n = c->objects; n; n = n->next)
	{
		DispObj_t* o = n->obj;
		if(!ObeysDrawLimit(c, o))
			continue;
		DispObj_DrawClipped(o, c->screen, &job.r, job.minKey);
	}
	return 1;
}

/* Paint the queued jobs through the pool.  `parallel` lets the pool's helpers
 * take jobs; the job count goes with it so a run of two bands wakes one helper
 * and not every one of them.  With `parallel` 0 - the default, or a small
 * update - the caller consumes the same queue alone and paints the same
 * pixels. */
static void Compositor_RunJobs(Compositor_t* c, int parallel)
{
#ifdef BGI_ANDROID
	CompositorFrame_t frame;
	int painted = c->jobCount > 0;
	int compare = gCompareObserver && painted && c->compareCooldown == 0;
	if(painted && c->compareCooldown)
		--c->compareCooldown;
	if((c->frameProbe && painted) || compare)
	{
		CompositorFrameStatus_t status = Compositor_CaptureFrame(c, &frame);
		compare = compare && status == COMPOSITOR_FRAME_READY;
		if(c->frameProbe)
		{
			++c->frameProbeCounts[status];
			if(++c->frameProbeSamples == 120)
				LogFrameProbe(c);
		}
	}
#endif
	WorkerPool_SetCallback(c->pool, Compositor_Worker, c);
	WorkerPool_Run(c->pool, parallel, c->jobCount);
	WorkerPool_SetCallback(c->pool, NULL, NULL);
#ifdef BGI_ANDROID
	if(compare)
	{
		CompositorCompareResult_t result = gCompareObserver(&frame, &c->screen->bmp);
		if(result == COMPOSITOR_COMPARE_STOP)
			gCompareObserver = NULL;
		else if(result == COMPOSITOR_COMPARE_CONTINUE)
			c->compareCooldown = 120;
	}
#endif
}

/* Paint the whole screen: in bands when banding is possible, else as one
 * job.  The dirty list is cleared afterwards and every object notified
 * (0xF0000000). */
void Compositor_RenderAll(Compositor_t* c)
{
	int banded = Compositor_CanBand(c), i;
	const Rect_t* screen = &c->screen->screen;
	int64_t area = (int64_t)(screen->r - screen->l + 1) * (screen->b - screen->t + 1);
	int parallel = banded && c->parallel && c->pool && c->pool->threads > 1 && area >= c->bandThreshold;
	c->jobCount = banded ? Compositor_SplitBands(c, NULL, &c->screen->screen) : 1;
	c->jobs = (BandJob_t*)BGI_Alloc((size_t)c->jobCount * sizeof(BandJob_t));
	c->nextJob = 0;
	if(c->jobCount > 1)
	{
		Rect_t* bands = (Rect_t*)BGI_Alloc((size_t)c->jobCount * sizeof(Rect_t));
		Compositor_SplitBands(c, bands, &c->screen->screen);
		for(i = 0; i < c->jobCount; i++)
		{
			c->jobs[i].r = bands[i];
			c->jobs[i].minKey = 0;
		}
		BGI_Free(bands);
	}
	else
	{
		c->jobs[0].r = c->screen->screen;
		c->jobs[0].minKey = 0;
	}
	Compositor_RunJobs(c, parallel);
	BGI_Free(c->jobs);
	c->jobs = NULL;
	Compositor_ClearDirty(c);
	Compositor_NotifyAll(c, 0xf0000000u, 0, 0);
}

/* Paint one frame: the dirty rectangles, each cut into bands, with the
 * objects that redraw every frame (setParam 0x7FFF0000, 1.494 on) dirtied
 * first.  Writes the repainted rectangles to `outRects` (room for maxDirty
 * of them) and returns their count, so that the caller can copy just
 * those to the window; -1 when the whole screen was painted instead
 * (a full redraw was requested, or banding is not possible). */
int Compositor_Render(Compositor_t* c, Rect_t* outRects)
{
	int* counts;
	uint32_t* keys;
	Rect_t* bands;
	DirtyNode_t* d;
	ObjNode_t* n;
	int count = 0, total = 0, i, k = 0, parallel = 0;

	// 1.494 on: the objects that redraw every frame (setParam 0x7FFF0000)
	for(n = c->objects; n; n = n->next)
		if(n->obj->redrawEveryFrame)
			n->obj->vt->invalidate(n->obj);
	if(c->fullRedraw || !Compositor_CanBand(c))
	{
		Compositor_RenderAll(c);
		return -1;
	}
	counts = (int*)BGI_Alloc((size_t)c->maxDirty * sizeof(int));
	keys = (uint32_t*)BGI_Alloc((size_t)c->maxDirty * sizeof(uint32_t));
	{
		// P1: how much of the screen this frame really repaints decides whether
		// waking helpers can pay for itself
		int64_t area = 0;
		for(d = c->dirty; d; d = d->next)
			area += (int64_t)(d->r.r - d->r.l + 1) * (d->r.b - d->r.t + 1);
		parallel = c->parallel && c->pool && c->pool->threads > 1 && area >= (int64_t)c->bandThreshold;
	}
	for(d = c->dirty; d; d = d->next, count++)
	{
		counts[count] = Compositor_SplitBands(c, NULL, &d->r);
		total += counts[count];
		keys[count] = d->minKey;
		outRects[count] = d->r;
	}
	c->jobCount = total;
	c->jobs = (BandJob_t*)BGI_Alloc((size_t)(total ? total : 1) * sizeof(BandJob_t));
	c->nextJob = 0;
	// room for one band per screen row, the most any rectangle can split into
	bands = (Rect_t*)BGI_Alloc((size_t)(c->screen->screen.b - c->screen->screen.t + 1) * sizeof(Rect_t) + sizeof(Rect_t));
	for(i = 0; i < count; i++)
	{
		if(counts[i] > 1)
		{
			int j, m = Compositor_SplitBands(c, bands, &outRects[i]);
			for(j = 0; j < m; j++, k++)
			{
				c->jobs[k].r = bands[j];
				c->jobs[k].minKey = keys[i];
			}
		}
		else
		{
			c->jobs[k].r = outRects[i];
			c->jobs[k].minKey = keys[i];
			k++;
		}
	}
	Compositor_RunJobs(c, parallel);
	BGI_Free(counts);
	BGI_Free(keys);
	BGI_Free(c->jobs);
	c->jobs = NULL;
	BGI_Free(bands);
	Compositor_ClearDirty(c);
	Compositor_NotifyAll(c, 0xf0000000u, 0, 0);
	return count;
}

/* "90 05": paint every object with key <= (prio << 20) | 0xFFFFF -
 * everything up to and including priority `prio` - into `dst`, which
 * stands in for the screen; the dirty list is not touched. */
void Compositor_Snapshot(Compositor_t* c, const Bmp_t* dst, int prio)
{
	Compositor_SnapshotOffset(c, dst, 0, 0, prio);
}

void Compositor_SnapshotOffset(Compositor_t* c, const Bmp_t* dst, int x, int y, int prio)
{
	ScreenBmp_t s;
	ObjNode_t* n;
	uint32_t limit = ((uint32_t)prio << 20) | 0xfffffu;
	int64_t left = -(int64_t)x, top = -(int64_t)y;
	int64_t right = left + dst->w - 1, bottom = top + dst->h - 1;
	if(left < INT32_MIN || top < INT32_MIN || right > INT32_MAX || bottom > INT32_MAX)
		return;
	s.bmp = *dst;
	s.screen = (Rect_t){(int32_t)left, (int32_t)top, (int32_t)right, (int32_t)bottom};
	for(n = c->objects; n; n = n->next)
	{
		DispObj_t* o = n->obj;
		if(o->vt->sortKey(o) <= limit)
			DispObj_DrawClipped(o, &s, &s.screen, 0);
	}
}
