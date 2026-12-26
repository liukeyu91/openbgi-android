/*
 * This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * perf_p0.c - the P0 host baseline of the engine plan: the fixed synthetic
 * scenes S00 (still), S01 (two small updates at opposite screen corners),
 * S02 (three semi-transparent sprites crossing, re-ordering and fading) and
 * S03 (the same scene painted serially, to prove the banded and single-job
 * paths produce identical pixels and that banding resumes afterwards).
 *
 * Nothing here uses game assets: every bitmap is generated in this file, and
 * every scene is a pure function of its frame number, so a run repeats exactly
 * on the same build.  Output: one CSV per scene (per frame) plus a JSON summary
 * on stdout, and optionnally a PPM of each checkpoint.
 *
 * What the numbers mean.  `compose_us` is the wall time of Compositor_Render
 * alone, measured with CLOCK_MONOTONIC around the call: it excludes script,
 * decoding and the window; the Android back end is not part of this target.
 * `workers` is the number of threads that could take a band job in this build,
 * which is what P1 changes; the current pool runs the callback on the calling
 * thread, so it stays 1 here.  `dirty_px` is the sum of the dirty rectangles
 * after the compositor clipped and merged them, `bbox_px` the area of their
 * bounding box, so S01 can show the gap the plan expects to find.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdint.h>
#include <errno.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define MakeDir(p) _mkdir(p)
#else
#define MakeDir(p) mkdir((p), 0755)
#endif

#include "bgi/common.h"
#include "bgi/pixbuf.h"
#include "bgi/gfx/bmpmgr.h"
#include "bgi/gfx/dispobj.h"
#include "bgi/gfx/compositor.h"
#include "bgi/gfx/sprite.h"
#include "../src/os/android/renderer.h"
#include "bgi/version.h"

#define MAX_DIRTY 64

static int gFailures;

#define CHECK(cond)                                                          \
	do                                                                       \
	{                                                                        \
		if(!(cond))                                                          \
		{                                                                    \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
			gFailures++;                                                     \
		}                                                                    \
	} while(0)

// ---- timing ------------------------------------------------------------------

static double NowUs(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec * 1e6 + (double)ts.tv_nsec / 1e3;
}

// ---- deterministic pixel content ---------------------------------------------

/* FNV-1a over the visible pixels of a bitmap, rows without the stride tail, so
 * that two builds with different pitch still compare on the picture. */
static uint64_t Checksum(const Bmp_t* b)
{
	uint64_t h = 1469598103934665603ull;
	int y, x;
	for(y = 0; y < b->h; y++)
	{
		const uint8_t* row = b->pixels + (size_t)y * (size_t)b->pitch;
		for(x = 0; x < b->w * b->bpp; x++)
		{
			h ^= row[x];
			h *= 1099511628211ull;
		}
	}
	return h;
}

/* a solid ARGB32 block with a distinct border, so a wrong blend or a shifted
 * copy changes the checksum rather than averaging out */
static void FillBlock(Bmp_t* b, uint32_t rgb, int alpha)
{
	int y, x;
	for(y = 0; y < b->h; y++)
	{
		uint32_t* row = (uint32_t*)(b->pixels + (size_t)y * (size_t)b->pitch);
		for(x = 0; x < b->w; x++)
		{
			int edge = x == 0 || y == 0 || x == b->w - 1 || y == b->h - 1;
			uint32_t c = edge ? (rgb ^ 0x00ffffffu) : rgb;
			row[x] = (c & 0x00ffffffu) | ((uint32_t)alpha << 24);
		}
	}
}

// ---- scene plumbing ----------------------------------------------------------

typedef struct FrameStat
{
	int index;
	double compose_us;
	int dirty_rects;
	int dirty_px;
	int bbox_px;
	int band_jobs;
	int banded;
	int workers;
	int caller_jobs;  // P1: jobs the caller's thread finished in this frame
	int helper_jobs;  // P1: jobs the helpers finished
	int helpers_used; // P1: helpers that took at least one
	/* Predicted upload and staging costs for the Android renderer. */
	int64_t up_bytes_merge;
	int64_t up_bytes_rects, up_bytes_full;
	int64_t pack_bytes_merge, pack_bytes_rects;
	double pack_us_merge;
	double pack_us_rects;
	int up_rects;
	uint64_t csum;
} FrameStat_t;

typedef struct Scene
{
	const char* id;
	int w, h;
	uint32_t bandPixels;
	ScreenBmp_t screen;
	Compositor_t comp;
	WorkerPool_t* pool;
	BmpMgr_t* bmps;
	int threads;
	/* a staging buffer the pack copies
	 * into, the canvas as it was before the frame (to find what really changed),
	 * and how big the staging area is. */
	uint8_t* packBuf;
	int64_t packCap;
	AndroidDamage_t lastUpload; // the rects-policy set of the last frame
} Scene_t;

static void PpmWrite(const char* path, const Bmp_t* b)
{
	FILE* f = fopen(path, "wb");
	int y, x;
	if(!f)
		return;
	fprintf(f, "P6\n%d %d\n255\n", b->w, b->h);
	for(y = 0; y < b->h; y++)
	{
		const uint8_t* row = b->pixels + (size_t)y * (size_t)b->pitch;
		for(x = 0; x < b->w; x++)
		{
			const uint8_t* p = row + (size_t)x * b->bpp;
			// BMP order in memory is B,G,R,(A) on little endian ARGB32
			uint8_t px[3] = {p[0], p[1], p[2]};
			fwrite(px, 1, 3, f);
		}
	}
	fclose(f);
}

/* P1 knobs, set from the command line once and read by every scene: the pool's
 * thread count, whether the helpers paint at all, and the dirty-pixel floor
 * under which a frame stays on the caller's thread. */
static int gThreads = 1;
static int gParallel = 0;
static int32_t gThreshold = 0x8000;

static int SceneOpen(Scene_t* s, const char* id, int w, int h, uint32_t bandPixels)
{
	memset(s, 0, sizeof *s);
	s->id = id;
	s->w = w;
	s->h = h;
	s->bandPixels = bandPixels;
	s->threads = gThreads;
	if(!Bmp_Alloc(&s->screen.bmp, w, h, PM_RGB32))
		return 0;
	// a known initial screen, so that an uncovered area is a real difference
	FillBlock(&s->screen.bmp, 0x00112233u, 0xff);
	s->screen.screen = (Rect_t){0, 0, w - 1, h - 1};
	s->bmps = BmpMgr_New(64);
	if(!s->bmps)
		return 0;
	DispObj_SetBmpMgrPtr(s->bmps);
	s->pool = WorkerPool_New(gThreads);
	if(!s->pool)
		return 0;
	// the pack staging area (a whole screen, the largest one box can be) and the
	// canvas before the frame, for the "what really changed" check
	s->packCap = (int64_t)w * h * 4;
	s->packBuf = (uint8_t*)malloc((size_t)s->packCap);
	if(!s->packBuf)
		return 0;
	Compositor_Ctor(&s->comp, MAX_DIRTY, &s->screen, bandPixels, s->pool);
	// P1: the helpers only paint when the scene asks for it; without these two
	// calls the compositor keeps the serial path and the P0 pixels
	Compositor_SetParallel(&s->comp, gParallel);
	Compositor_SetBandThreshold(&s->comp, gThreshold);
	return 1;
}

static void SceneClose(Scene_t* s, Sprite_t* const* sprites, size_t count)
{
	size_t i;
	// The compositor only owns its list nodes; our stack sprites own their caches.
	Compositor_Dtor(&s->comp);
	WorkerPool_Delete(s->pool);
	for(i = 0; i < count; ++i)
		Sprite_Dtor(sprites[i]);
	BmpMgr_Delete(s->bmps);
	Bmp_Free(&s->screen.bmp);
	free(s->packBuf);
}

// packs one damage set the way the Android renderer does (defined below)
static double PackSet(Scene_t* s, const AndroidDamage_t* d, AndroidUploadMode_t mode,
	int64_t* bytes, int64_t* packed);

/* Paint one frame and fill the statistics.  `mark` is what the scene wants
 * repainted this frame; the scene owns the dirty rectangles, exactly like the
 * display objects do through invalidate(). */
static void Paint(Scene_t* s, FrameStat_t* st, int index, Rect_t* rects, int nrects)
{
	Rect_t out[MAX_DIRTY];
	int i, count;
	int32_t bl = s->w - 1, bt = s->h - 1, br = 0, bb = 0;
	int64_t area = 0;
	double t0;

	st->index = index;
	st->workers = s->comp.pool ? s->comp.pool->threads : 1;
	for(i = 0; i < nrects; i++)
		Compositor_AddDirty(&s->comp, 0, &rects[i]);

	st->banded = Compositor_CanBand(&s->comp);
	t0 = NowUs();
	count = Compositor_Render(&s->comp, out);
	st->compose_us = NowUs() - t0;
	WorkerPool_LastRun(s->comp.pool, NULL, &st->caller_jobs, &st->helper_jobs, &st->helpers_used);

	if(count < 0)
	{
		// RenderAll painted the whole screen: it cuts it into bands only when
		// banding is allowed (CanBand), otherwise it is a single job
		st->dirty_rects = 1;
		area = (int64_t)s->w * s->h;
		st->band_jobs = st->banded ? Compositor_SplitBands(&s->comp, NULL, &s->screen.screen) : 1;
		bl = 0;
		bt = 0;
		br = s->w - 1;
		bb = s->h - 1;
	}
	else
	{
		st->dirty_rects = count;
		st->band_jobs = 0;
		for(i = 0; i < count; i++)
		{
			area += (int64_t)(out[i].r - out[i].l + 1) * (out[i].b - out[i].t + 1);
			if(out[i].l < bl)
				bl = out[i].l;
			if(out[i].t < bt)
				bt = out[i].t;
			if(out[i].r > br)
				br = out[i].r;
			if(out[i].b > bb)
				bb = out[i].b;
			st->band_jobs += Compositor_SplitBands(&s->comp, NULL, &out[i]);
		}
	}
	st->dirty_px = (int)area;
	st->bbox_px = count != 0 && br >= bl && bb >= bt ? (br - bl + 1) * (bb - bt + 1) : 0;
	{
		AndroidDamage_t rects = {0};
		if(count < 0)
			rects = (AndroidDamage_t){.r=s->w, .b=s->h};
		for(i = 0; i < count; i++)
		{
			Rect_t a = out[i];
			AndroidDamageAdd(&rects,a.l,a.t,a.r+1,a.b+1,s->w,s->h,1);
		}
		st->pack_us_merge = PackSet(s, &rects, ANDROID_UPLOAD_BOX, &st->up_bytes_merge, &st->pack_bytes_merge);
		st->pack_us_rects = PackSet(s, &rects, ANDROID_UPLOAD_RECTS, &st->up_bytes_rects, &st->pack_bytes_rects);
		st->up_rects = AndroidUploadCount(&rects,ANDROID_UPLOAD_RECTS);
		st->up_bytes_full = AndroidUploadCount(&rects,ANDROID_UPLOAD_FULL) ? (int64_t)s->w*s->h*4 : 0;
		s->lastUpload = rects;
	}
	st->csum = Checksum(&s->screen.bmp);
}

static void CsvHeader(FILE* f)
{
	fprintf(f, "frame,compose_us,dirty_rects,dirty_px,bbox_px,band_jobs,banded,workers,"
		"caller_jobs,helper_jobs,helpers_used,up_rects,up_bytes_merge,up_bytes_rects,"
		"pack_us_merge,pack_us_rects,checksum,up_bytes_full,pack_bytes_merge,pack_bytes_rects\n");
}

static void CsvRow(FILE* f, const FrameStat_t* st)
{
	fprintf(f, "%d,%.3f,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%lld,%lld,%.3f,%.3f,%016llx,%lld,%lld,%lld\n",
		st->index, st->compose_us, st->dirty_rects, st->dirty_px, st->bbox_px, st->band_jobs,
		st->banded, st->workers, st->caller_jobs, st->helper_jobs, st->helpers_used, st->up_rects,
		(long long)st->up_bytes_merge, (long long)st->up_bytes_rects, st->pack_us_merge,
		st->pack_us_rects, (unsigned long long)st->csum, (long long)st->up_bytes_full,
		(long long)st->pack_bytes_merge, (long long)st->pack_bytes_rects);
}

/* every rectangle the scene changed lies inside one of the set's
 * rectangles, so the rects policy uploads all the changed pixels (and only
 * unchanged ones where rectangles touch).  This is the correctness half of the
 * claim; the byte counts are the other half. */
static int SetCovers(const AndroidDamage_t* d, const Rect_t* req, int n)
{
	int i, j;
	for(i = 0; i < n; i++)
	{
		int inside = 0;
		for(j = 0; j < AndroidDamageCount(d); j++)
		{
			AndroidRect_t r = AndroidDamageRect(d,j);
			if(req[i].l >= r.l && req[i].t >= r.t && req[i].r < r.r && req[i].b < r.b)
			{
				inside = 1;
				break;
			}
		}
		if(!inside)
			return 0;
	}
	return 1;
}

/* pack one set the way src/os/android/renderer.c does: a full-width
 * rectangle goes to the texture straight from the canvas (no copy at all),
 * anything narrower is copied row by row.  Returns the microseconds spent
 * copying and, in `bytes`, what the upload would be. */
static double PackSet(Scene_t* s, const AndroidDamage_t* d, AndroidUploadMode_t mode,
	int64_t* bytes, int64_t* packed)
{
	const uint32_t* canvas = (const uint32_t*)s->screen.bmp.pixels;
	int pitch = s->screen.bmp.pitch / 4;
	double t0 = NowUs();
	int64_t total = 0;
	*packed = 0;
	for(int i = 0; i < AndroidUploadCount(d,mode); i++)
	{
		AndroidRect_t r = AndroidUploadRect(d,mode,s->w,s->h,i);
		int dw = r.r-r.l, dh = r.b-r.t;
		total += (int64_t)dw*dh*4;
		if(dw != pitch)
		{
			AndroidPackRows((uint32_t*)s->packBuf,canvas,pitch,r.l,r.t,dw,dh);
			*packed += (int64_t)dw*dh*4;
		}
	}
	*bytes = total;
	return NowUs() - t0;
}

// ---- S00: a still screen -----------------------------------------------------
/* One full paint, then 299 frames that change nothing: the compositor must
 * report no repainted rectangle and no work, and the picture must not drift. */
static void SceneS00(const char* outDir, int frames)
{
	Scene_t s;
	Sprite_t bg, a, b;
	FrameStat_t st;
	FILE* csv;
	char path[512];
	int i;
	uint64_t first = 0;

	printf("{\"scene\":\"S00\",\"size\":\"%dx%d\",\"frames\":%d}\n", 1280, 720, frames);
	if(!SceneOpen(&s, "S00", 1280, 720, 0x20000u))
	{
		CHECK(0 && "S00 scene open");
		return;
	}
	BmpMgr_Create(s.bmps, 0, 1280, 720, PM_ARGB32);
	BmpMgr_GetInfo(s.bmps, &bg.obj.bmp, 0);
	FillBlock(&bg.obj.bmp, 0x000a141eu, 0xff);
	BmpMgr_Create(s.bmps, 1, 160, 120, PM_ARGB32);
	BmpMgr_GetInfo(s.bmps, &a.obj.bmp, 1);
	FillBlock(&a.obj.bmp, 0x00c04020u, 0xff);
	BmpMgr_Create(s.bmps, 2, 120, 200, PM_ARGB32);
	BmpMgr_GetInfo(s.bmps, &b.obj.bmp, 2);
	FillBlock(&b.obj.bmp, 0x0020a060u, 0xff);

	Sprite_Ctor(&bg, 1);
	Sprite_Set(&bg, 0, 0, 0, 0x80, 0x100, 0);
	Sprite_Ctor(&a, 2);
	Sprite_Set(&a, 200, 150, 1, 0x80, 0x100, 10);
	Sprite_Ctor(&b, 3);
	Sprite_Set(&b, 900, 400, 2, 0x80, 0x100, 20);
	DispObj_SetVisible(&bg.obj, 1);
	DispObj_SetVisible(&a.obj, 1);
	DispObj_SetVisible(&b.obj, 1);
	Compositor_Add(&s.comp, &bg.obj);
	Compositor_Add(&s.comp, &a.obj);
	Compositor_Add(&s.comp, &b.obj);

	snprintf(path, sizeof path, "%s/S00.csv", outDir);
	csv = fopen(path, "w");
	if(!csv)
	{
		CHECK(0 && "csv open"); // a missing output dir must not pass silently
		goto cleanup;
	}
	CsvHeader(csv);
	for(i = 0; i < frames; i++)
	{
		Rect_t full = {0, 0, s.w - 1, s.h - 1};
		if(i == 0)
			Paint(&s, &st, i, &full, 1);
		else
			Paint(&s, &st, i, NULL, 0);
		CsvRow(csv, &st);
		if(i == 0)
			first = st.csum;
		else
			CHECK(st.csum == first); // a still screen never changes
		if(i > 0)
			CHECK(st.dirty_rects == 0 && !st.up_rects && !st.up_bytes_merge &&
				!st.up_bytes_rects && !st.up_bytes_full);
	}
	fclose(csv);
	snprintf(path, sizeof path, "%s/S00.ppm", outDir);
	PpmWrite(path, &s.screen.bmp);
cleanup:
	SceneClose(&s, (Sprite_t*[]){&bg, &a, &b}, 3);
}

// ---- S01: two small updates at opposite corners ------------------------------

/* Two 48x48 squares move one pixel per frame at the top-left and the
 * bottom-right corner.  Only their own rectangles are dirty: the interesting
 * number is dirty_px against bbox_px, the cost the host still pays today
 * because frame.c merges every change into one bounding box. */
static void SceneS01(const char* outDir, int frames)
{
	Scene_t s;
	Sprite_t bg, a, b;
	FrameStat_t st;
	FILE* csv;
	char path[512];
	int i;
	int64_t sum_dirty = 0, sum_bbox = 0;
	int64_t sum_bm = 0, sum_br = 0;
	double sum_pm = 0, sum_pr = 0;
	int prevAx = -1, prevAy = -1, prevBx = -1, prevBy = -1;

	printf("{\"scene\":\"S01\",\"size\":\"1280x720\",\"frames\":%d}\n", frames);
	if(!SceneOpen(&s, "S01", 1280, 720, 0x20000u))
	{
		CHECK(0 && "S01 scene open");
		return;
	}
	BmpMgr_Create(s.bmps, 0, 1280, 720, PM_ARGB32);
	BmpMgr_GetInfo(s.bmps, &bg.obj.bmp, 0);
	FillBlock(&bg.obj.bmp, 0x000a141eu, 0xff);
	BmpMgr_Create(s.bmps, 1, 48, 48, PM_ARGB32);
	BmpMgr_GetInfo(s.bmps, &a.obj.bmp, 1);
	FillBlock(&a.obj.bmp, 0x00d0a020u, 0xff);
	BmpMgr_Create(s.bmps, 2, 48, 48, PM_ARGB32);
	BmpMgr_GetInfo(s.bmps, &b.obj.bmp, 2);
	FillBlock(&b.obj.bmp, 0x0020d0c0u, 0xff);

	Sprite_Ctor(&bg, 1);
	Sprite_Set(&bg, 0, 0, 0, 0x80, 0x100, 0);
	Sprite_Ctor(&a, 2);
	Sprite_Set(&a, 32, 32, 1, 0x80, 0x100, 10);
	Sprite_Ctor(&b, 3);
	Sprite_Set(&b, s.w - 80, s.h - 80, 2, 0x80, 0x100, 20);
	DispObj_SetVisible(&bg.obj, 1);
	DispObj_SetVisible(&a.obj, 1);
	DispObj_SetVisible(&b.obj, 1);
	Compositor_Add(&s.comp, &bg.obj);
	Compositor_Add(&s.comp, &a.obj);
	Compositor_Add(&s.comp, &b.obj);

	snprintf(path, sizeof path, "%s/S01.csv", outDir);
	csv = fopen(path, "w");
	if(!csv)
	{
		CHECK(0 && "csv open"); // a missing output dir must not pass silently
		goto cleanup;
	}
	CsvHeader(csv);
	for(i = 0; i < frames; i++)
	{
		Rect_t rects[4];
		int ax = 32 + (i % 200), ay = 32 + (i % 160);
		int bx = s.w - 80 - (i % 200), by = s.h - 80 - (i % 160);
		int n = 0;
		DispObj_SetPos(&a.obj, ax, ay);
		DispObj_SetPos(&b.obj, bx, by);
		if(i == 0)
		{
			rects[n++] = (Rect_t){0, 0, s.w - 1, s.h - 1}; // first frame: everything
		}
		else
		{
			// the old and the new rectangle of each square
			if(prevAx >= 0)
			{
				rects[n++] = (Rect_t){prevAx, prevAy, prevAx + 47, prevAy + 47};
				rects[n++] = (Rect_t){prevBx, prevBy, prevBx + 47, prevBy + 47};
			}
			rects[n++] = (Rect_t){ax, ay, ax + 47, ay + 47};
			rects[n++] = (Rect_t){bx, by, bx + 47, by + 47};
		}
		Paint(&s, &st, i, rects, n);
		CsvRow(csv, &st);
		// the rects policy must still cover everything the scene changed
		CHECK(SetCovers(&s.lastUpload, rects, n));
		if(i > 0)
		{
			// four 48x48 rectangles at most; the compositor may merge overlaps
			CHECK(st.dirty_px <= 4 * 48 * 48);
			sum_dirty += st.dirty_px;
			sum_bbox += st.bbox_px;
			sum_bm += st.up_bytes_merge;
			sum_br += st.up_bytes_rects;
			sum_pm += st.pack_us_merge;
			sum_pr += st.pack_us_rects;
		}
		prevAx = ax;
		prevAy = ay;
		prevBx = bx;
		prevBy = by;
	}
	fclose(csv);
	if(frames > 1)
	{
		printf("  S01 dirty_px/bbox_px = %.4f (%.0f / %.0f avg)\n",
			(float)sum_dirty / (float)sum_bbox, (double)sum_dirty / (frames - 1),
			(double)sum_bbox / (frames - 1));
		printf("  S01 upload: merge %.1f KB / %.2f us, rects %.1f KB / %.2f us "
			"-> bytes %.1f%%, pack %.1f%%\n",
			(double)sum_bm / (frames - 1) / 1024.0, sum_pm / (frames - 1),
			(double)sum_br / (frames - 1) / 1024.0, sum_pr / (frames - 1),
			sum_bm ? 100.0 * (double)sum_br / (double)sum_bm : 0.0,
			sum_pm > 0 ? 100.0 * sum_pr / sum_pm : 0.0);
	}
	snprintf(path, sizeof path, "%s/S01.ppm", outDir);
	PpmWrite(path, &s.screen.bmp);
cleanup:
	SceneClose(&s, (Sprite_t*[]){&bg, &a, &b}, 3);
}

// ---- S02: three crossing semi-transparent sprites ----------------------------

typedef struct S02Result
{
	double p95_compose_us;
	double p50_compose_us;
	double max_compose_us;
	uint64_t csum;
	int frames;
	int max_band_jobs;
} S02Result_t;

static int CmpDouble(const void* a, const void* b)
{
	double x = *(const double*)a, y = *(const double*)b;
	return x < y ? -1 : x > y ? 1 : 0;
}

/* Three 640x480 half-transparent sprites cross, swap order and fade.  Each
 * frame dirties the union of their old and new rectangles; the checkpoints
 * (first overlap, order swap, fade end) are written as PPM. */
static void SceneS02(const char* outDir, int w, int h, int frames, S02Result_t* out)
{
	Scene_t s;
	Sprite_t bg, s0, s1, s2;
	FrameStat_t st;
	FrameStat_t* all;
	FILE* csv;
	char path[512];
	int i, n = 0;

	printf("{\"scene\":\"S02\",\"size\":\"%dx%d\",\"frames\":%d}\n", w, h, frames);
	if(!SceneOpen(&s, "S02", w, h, 0x20000u))
	{
		CHECK(0 && "S02 scene open");
		return;
	}
	BmpMgr_Create(s.bmps, 0, w, h, PM_ARGB32);
	BmpMgr_GetInfo(s.bmps, &bg.obj.bmp, 0);
	FillBlock(&bg.obj.bmp, 0x00101824u, 0xff);
	BmpMgr_Create(s.bmps, 1, 640, 480, PM_ARGB32);
	BmpMgr_GetInfo(s.bmps, &s0.obj.bmp, 1);
	FillBlock(&s0.obj.bmp, 0x00e03040u, 0xff);
	BmpMgr_Create(s.bmps, 2, 640, 480, PM_ARGB32);
	BmpMgr_GetInfo(s.bmps, &s1.obj.bmp, 2);
	FillBlock(&s1.obj.bmp, 0x0030e050u, 0xff);
	BmpMgr_Create(s.bmps, 3, 640, 480, PM_ARGB32);
	BmpMgr_GetInfo(s.bmps, &s2.obj.bmp, 3);
	FillBlock(&s2.obj.bmp, 0x004050e0u, 0xff);

	Sprite_Ctor(&bg, 1);
	Sprite_Set(&bg, 0, 0, 0, 0x80, 0x100, 0);
	Sprite_Ctor(&s0, 2);
	Sprite_Set(&s0, 100, 100, 1, 0x80, 0x80, 10);
	Sprite_Ctor(&s1, 3);
	Sprite_Set(&s1, 400, 160, 2, 0x80, 0x80, 11);
	Sprite_Ctor(&s2, 4);
	Sprite_Set(&s2, 700, 220, 3, 0x80, 0x80, 12);
	DispObj_SetVisible(&bg.obj, 1);
	DispObj_SetVisible(&s0.obj, 1);
	DispObj_SetVisible(&s1.obj, 1);
	DispObj_SetVisible(&s2.obj, 1);
	Compositor_Add(&s.comp, &bg.obj);
	Compositor_Add(&s.comp, &s0.obj);
	Compositor_Add(&s.comp, &s1.obj);
	Compositor_Add(&s.comp, &s2.obj);

	all = (FrameStat_t*)calloc((size_t)frames, sizeof *all);
	snprintf(path, sizeof path, "%s/S02_%dx%d.csv", outDir, w, h);
	csv = fopen(path, "w");
	if(!csv || !all)
	{
		CHECK(0 && "csv open or frame allocation");
		if(csv)
			fclose(csv);
		goto cleanup;
	}
	CsvHeader(csv);
	for(i = 0; i < frames; i++)
	{
		Rect_t rects[8];
		int px0 = s0.obj.x, py0 = s0.obj.y;
		int px1 = s1.obj.x, py1 = s1.obj.y;
		int px2 = s2.obj.x, py2 = s2.obj.y;
		int k = 0, phase = i % 120;
		// a slow left-right sweep, in opposite directions, with a fade
		int x0 = 60 + (int)((long)phase * 8 % (w > 1440 ? 900 : 700));
		int x1 = w - 700 - (int)((long)phase * 5 % 600);
		int x2 = 200 + (int)((long)phase * 11 % 800);
		int y2 = 120 + (int)((long)phase * 3 % 400);
		int eff = (phase < 60) ? 0x80 : 0x82; // normal blend, then additive
		int lvl = 0x40 + (phase * 3) % 0xc0;
		DispObj_SetPos(&s0.obj, x0, 100);
		DispObj_SetPos(&s1.obj, x1, 160);
		DispObj_SetPos(&s2.obj, x2, y2);
		DispObj_SetEffect(&s0.obj, eff);
		DispObj_SetEffect(&s1.obj, eff);
		DispObj_SetLevel(&s0.obj, lvl);
		DispObj_SetLevel(&s1.obj, lvl);
		// the order swap: every 40 frames the middle sprite goes on top
		if((i / 40) % 2)
		{
			s0.obj.priority = 12;
			s1.obj.priority = 10;
		}
		else
		{
			s0.obj.priority = 10;
			s1.obj.priority = 12;
		}
		Compositor_Resort(&s.comp, &s0.obj);
		Compositor_Resort(&s.comp, &s1.obj);
		if(i == 0)
		{
			rects[k++] = (Rect_t){0, 0, w - 1, h - 1};
		}
		else
		{
			rects[k++] = (Rect_t){px0, py0, px0 + 639, py0 + 479};
			rects[k++] = (Rect_t){x0, 100, x0 + 639, 579};
			rects[k++] = (Rect_t){px1, py1, px1 + 639, py1 + 479};
			rects[k++] = (Rect_t){x1, 160, x1 + 639, 639};
			rects[k++] = (Rect_t){px2, py2, px2 + 639, py2 + 479};
			rects[k++] = (Rect_t){x2, y2, x2 + 639, y2 + 479};
		}
		Paint(&s, &st, i, rects, k);
		all[n++] = st;
		CsvRow(csv, &st);
		if(i == 30 || i == 40 || i == 80)
		{
			snprintf(path, sizeof path, "%s/S02_%dx%d_f%03d.ppm", outDir, w, h, i);
			PpmWrite(path, &s.screen.bmp);
		}
	}
	fclose(csv);

	{
		double* v = (double*)calloc((size_t)n, sizeof *v);
		int j;
		if(!v)
		{
			CHECK(0 && "statistics allocation");
			goto cleanup;
		}
		for(j = 0; j < n; j++)
			v[j] = all[j].compose_us;
		qsort(v, (size_t)n, sizeof *v, CmpDouble);
		out->frames = n;
		out->p50_compose_us = v[(n - 1) / 2];
		out->p95_compose_us = v[(n * 95 - 1) / 100];
		out->max_compose_us = v[n - 1];
		out->csum = all[n - 1].csum;
		out->max_band_jobs = 0;
		for(j = 0; j < n; j++)
			if(all[j].band_jobs > out->max_band_jobs)
				out->max_band_jobs = all[j].band_jobs;
		printf("  S02 %dx%d p50=%.1fus p95=%.1fus max=%.1fus max_bands=%d csum=%016llx\n", w, h,
			out->p50_compose_us, out->p95_compose_us, out->max_compose_us, out->max_band_jobs,
			(unsigned long long)out->csum);
		free(v);
	}
cleanup:
	free(all);
	SceneClose(&s, (Sprite_t*[]){&bg, &s0, &s1, &s2}, 4);
}

// ---- S03: the serial fallback paints the same pixels -------------------------

/* Paint the S02 scene twice from the same state: once banded, once with
 * banding forbidden (background type 7, the gradient background).  The two
 * pictures must be bit-identical; afterwards banding must come back.  This is
 * the "serial reference" every later parallel experiment is diffed against. */
static void SceneS03(const char* outDir)
{
	Scene_t s;
	Sprite_t bg, s0, s1, s2;
	Rect_t full;
	FrameStat_t banded, serial, resumed;
	uint64_t ref;
	int i;

	printf("{\"scene\":\"S03\",\"size\":\"1280x720\",\"frames\":3}\n");
	if(!SceneOpen(&s, "S03", 1280, 720, 0x20000u))
	{
		CHECK(0 && "S03 scene open");
		return;
	}
	BmpMgr_Create(s.bmps, 0, 1280, 720, PM_ARGB32);
	BmpMgr_GetInfo(s.bmps, &bg.obj.bmp, 0);
	FillBlock(&bg.obj.bmp, 0x00101824u, 0xff);
	BmpMgr_Create(s.bmps, 1, 640, 480, PM_ARGB32);
	BmpMgr_GetInfo(s.bmps, &s0.obj.bmp, 1);
	FillBlock(&s0.obj.bmp, 0x00e03040u, 0xff);
	BmpMgr_Create(s.bmps, 2, 640, 480, PM_ARGB32);
	BmpMgr_GetInfo(s.bmps, &s1.obj.bmp, 2);
	FillBlock(&s1.obj.bmp, 0x0030e050u, 0xff);
	BmpMgr_Create(s.bmps, 3, 640, 480, PM_ARGB32);
	BmpMgr_GetInfo(s.bmps, &s2.obj.bmp, 3);
	FillBlock(&s2.obj.bmp, 0x004050e0u, 0xff);

	Sprite_Ctor(&bg, 1);
	Sprite_Set(&bg, 0, 0, 0, 0x80, 0x100, 0);
	Sprite_Ctor(&s0, 2);
	Sprite_Set(&s0, 100, 100, 1, 0x80, 0x80, 10);
	Sprite_Ctor(&s1, 3);
	Sprite_Set(&s1, 300, 160, 2, 0x80, 0x80, 11);
	Sprite_Ctor(&s2, 4);
	Sprite_Set(&s2, 500, 220, 3, 0x80, 0x80, 12);
	DispObj_SetVisible(&bg.obj, 1);
	DispObj_SetVisible(&s0.obj, 1);
	DispObj_SetVisible(&s1.obj, 1);
	DispObj_SetVisible(&s2.obj, 1);
	Compositor_Add(&s.comp, &bg.obj);
	Compositor_Add(&s.comp, &s0.obj);
	Compositor_Add(&s.comp, &s1.obj);
	Compositor_Add(&s.comp, &s2.obj);

	full = (Rect_t){0, 0, s.w - 1, s.h - 1};

	// 1. banded (the normal path)
	CHECK(Compositor_CanBand(&s.comp) == 1);
	Paint(&s, &banded, 0, &full, 1);
	ref = banded.csum;
	printf("  S03 banded: bands=%d dirty=%dpx %.1fus csum=%016llx\n", banded.band_jobs,
		banded.dirty_px, banded.compose_us, (unsigned long long)ref);
	CHECK(banded.band_jobs > 1);

	// 2. the same picture with banding forbidden: one job, whole screen
	Compositor_SetBgType(&s.comp, 7);
	CHECK(Compositor_CanBand(&s.comp) == 0);
	Compositor_InvalidateAll(&s.comp);
	Paint(&s, &serial, 1, &full, 1);
	printf("  S03 serial: bands=%d dirty=%dpx %.1fus csum=%016llx\n", serial.band_jobs,
		serial.dirty_px, serial.compose_us, (unsigned long long)serial.csum);
	CHECK(serial.dirty_rects == 1);
	CHECK(serial.csum == ref); // identical pixels: the fallback is not a different picture

	// 3. banding resumes and still matches
	Compositor_SetBgType(&s.comp, 0);
	CHECK(Compositor_CanBand(&s.comp) == 1);
	Compositor_InvalidateAll(&s.comp);
	Paint(&s, &resumed, 2, &full, 1);
	printf("  S03 resumed: bands=%d dirty=%dpx %.1fus csum=%016llx\n", resumed.band_jobs,
		resumed.dirty_px, resumed.compose_us, (unsigned long long)resumed.csum);
	CHECK(resumed.band_jobs > 1);
	CHECK(resumed.csum == ref);

	{
		char path[512];
		snprintf(path, sizeof path, "%s/S03.ppm", outDir);
		PpmWrite(path, &s.screen.bmp);
	}
	(void)i;
	SceneClose(&s, (Sprite_t*[]){&bg, &s0, &s1, &s2}, 4);
}

// ---- main --------------------------------------------------------------------

static void CheckUpload(void)
{
	AndroidDamage_t d = {0};
	uint32_t src[] = {0,1,2,3,4,5}, dst[4];
	AndroidPackRows(dst,src,3,1,0,2,2);
	CHECK(dst[0]==1 && dst[1]==2 && dst[2]==4 && dst[3]==5);
	CHECK(AndroidUploadCount(&d,ANDROID_UPLOAD_FULL)==0);
	AndroidDamageAdd(&d,2,3,4,5,64,48,1);
	CHECK(AndroidUploadCount(&d,ANDROID_UPLOAD_FULL)==1);
	AndroidRect_t full = AndroidUploadRect(&d,ANDROID_UPLOAD_FULL,64,48,0);
	CHECK(full.l==0 && full.t==0 && full.r==64 && full.b==48);
	for(int split=0; split<=1; ++split)
	{
		d = (AndroidDamage_t){0};
		AndroidDamageAdd(&d,-2,-2,1,1,64,64,split);
		AndroidDamageAdd(&d,63,63,80,80,64,64,split);
		CHECK(AndroidDamageCount(&d)==1+split);
		CHECK(d.l==0 && d.t==0 && d.r==64 && d.b==64);
		AndroidDamageAdd(&d,0,0,64,64,64,64,split);
		CHECK(AndroidDamageCount(&d)==1);
	}
	d = (AndroidDamage_t){0};
	for(int i=0; i<ANDROID_DAMAGE_MAX+3; ++i)
		AndroidDamageAdd(&d,i,0,i+1,1,64,64,1);
	AndroidRect_t box = AndroidDamageRect(&d,0);
	CHECK(AndroidDamageCount(&d)==1 && box.l==0 && box.r==ANDROID_DAMAGE_MAX+3);
	d = (AndroidDamage_t){.r=64,.b=64};
	AndroidDamageAdd(&d,0,0,1,1,64,64,1);
	AndroidDamageAdd(&d,2,2,3,3,64,64,1);
	CHECK(AndroidDamageCount(&d)==1 && AndroidDamageRect(&d,0).b==64);
}

int main(int argc, char** argv)
{
	const char* outDir = NULL;
	int frames = 0;
	int i;
	char smokeDir[512];
	S02Result_t r720, r1080;

	for(i = 1; i < argc; i++)
	{
		if(strcmp(argv[i], "--frames") == 0 && i + 1 < argc)
			frames = atoi(argv[++i]);
		else if(strcmp(argv[i], "--out") == 0 && i + 1 < argc)
			outDir = argv[++i];
		else if(strcmp(argv[i], "--threads") == 0 && i + 1 < argc)
			gThreads = atoi(argv[++i]);
		else if(strcmp(argv[i], "--parallel") == 0)
			gParallel = 1;
		else if(strcmp(argv[i], "--threshold") == 0 && i + 1 < argc)
			gThreshold = (int32_t)atoi(argv[++i]);
		else
			outDir = argv[i];
	}
	/* Without --out (which is how the repository's `make test` runs every
	 * target) this is a smoke run: a few frames into a scratch directory, so
	 * the suite stays quick and the tree is not littered with CSVs. */
	if(!outDir)
	{
		const char* tmp = getenv("TMPDIR");
		if(!tmp || !*tmp)
			tmp = getenv("TEMP");
		if(!tmp || !*tmp)
			tmp = "/tmp";
		snprintf(smokeDir, sizeof smokeDir, "%s/openbgi-p0-smoke", tmp);
		outDir = smokeDir;
		if(!frames)
			frames = 30;
	}
	if(!frames)
		frames = 300;
	if(MakeDir(outDir) != 0 && errno != EEXIST)
		CHECK(0 && "out dir"); // fopen below will fail loudly too
	printf("{\"mode\":\"%s\",\"threads\":%d,\"threshold\":%d,\"frames\":%d}\n",
		gParallel ? "parallel" : "serial", gThreads, (int)gThreshold, frames);

	// the newest profile, so that the sprite code takes its final paths
	Engine_SelectProfile("1.680");

	CheckUpload();
	SceneS00(outDir, frames);
	SceneS01(outDir, frames * 2);
	SceneS02(outDir, 1280, 720, frames, &r720);
	SceneS02(outDir, 1920, 1080, frames, &r1080);
	SceneS03(outDir);

	printf("{\"result\":\"%s\",\"failures\":%d}\n", gFailures ? "FAIL" : "PASS", gFailures);
	return gFailures ? 1 : 0;
}
