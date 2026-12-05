/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_ANDROID_RENDERER_H
#define BGI_ANDROID_RENDERER_H
#include <stdint.h>
#include <string.h>
#include "viewport.h"

struct ANativeWindow;

/* Half-open canvas coordinates. A nonempty box with count zero must
 * be uploaded in full, even if more changes arrive before presentation. */
#define ANDROID_DAMAGE_MAX 16
typedef struct AndroidRect { int l,t,r,b; } AndroidRect_t;
typedef struct AndroidDamage {
    int l,t,r,b,count;
    AndroidRect_t rect[ANDROID_DAMAGE_MAX];
} AndroidDamage_t;

typedef enum AndroidUploadMode {
    ANDROID_UPLOAD_BOX,
    ANDROID_UPLOAD_RECTS,
    ANDROID_UPLOAD_FULL,
} AndroidUploadMode_t;

AndroidUploadMode_t OsAndroid_UploadMode(void);
void OsAndroid_ConfigureUploads(void);

static inline void AndroidDamageAdd(AndroidDamage_t* d,int l,int t,int r,int b,int w,int h,int split)
{
    if(l<0) l=0;
    if(t<0) t=0;
    if(r>w) r=w;
    if(b>h) b=h;
    if(l>=r || t>=b) return;
    if(d->l>=d->r || d->t>=d->b) {
        d->l=l; d->t=t; d->r=r; d->b=b;
    } else {
        if(l<d->l) d->l=l;
        if(t<d->t) d->t=t;
        if(r>d->r) d->r=r;
        if(b>d->b) d->b=b;
        if(!d->count) return;
    }
    if(!split) { d->count=0; return; }
    for(int i=0;i<d->count;) {
        AndroidRect_t a=d->rect[i];
        if(a.l<=l && a.t<=t && a.r>=r && a.b>=b) return;
        if(l<=a.l && t<=a.t && r>=a.r && b>=a.b)
            d->rect[i]=d->rect[--d->count];
        else ++i;
    }
    if(d->count==ANDROID_DAMAGE_MAX) { d->count=0; return; }
    d->rect[d->count++]=(AndroidRect_t){l,t,r,b};
}

static inline int AndroidDamageCount(const AndroidDamage_t* d)
{
    if(d->l>=d->r || d->t>=d->b) return 0;
    return d->count ? d->count : 1;
}

static inline void AndroidPackRows(uint32_t* dst,const uint32_t* src,int pitch,int l,int t,int w,int h)
{
    for(int y=0;y<h;y++)
        memcpy(dst+(size_t)y*w,src+(size_t)(t+y)*pitch+l,(size_t)w*sizeof *dst);
}

static inline AndroidRect_t AndroidDamageRect(const AndroidDamage_t* d,int i)
{
    return d->count>1 ? d->rect[i] : (AndroidRect_t){d->l,d->t,d->r,d->b};
}
static inline int AndroidUploadCount(const AndroidDamage_t* d, AndroidUploadMode_t mode)
{
    return mode == ANDROID_UPLOAD_RECTS ? AndroidDamageCount(d) : AndroidDamageCount(d) != 0;
}

static inline AndroidRect_t AndroidUploadRect(const AndroidDamage_t* d, AndroidUploadMode_t mode,
    int w, int h, int i)
{
    if(mode == ANDROID_UPLOAD_FULL) return (AndroidRect_t){0,0,w,h};
    if(mode == ANDROID_UPLOAD_RECTS) return AndroidDamageRect(d,i);
    return (AndroidRect_t){d->l,d->t,d->r,d->b};
}

typedef struct AndroidRenderStats {
    uint64_t frames,full,partial,bytes,packedBytes,errors;
} AndroidRenderStats_t;
AndroidRenderStats_t OsAndroid_RenderStats(void);
static inline int AndroidFrameDue(int skipping, int urgent, uint64_t previous, uint64_t now)
{
    return !skipping || urgent || !previous || now < previous || now - previous >= UINT64_C(32000000);
}
/* All calls, including cleanup, run on the engine thread without the host lock. */
int OsAndroid_RenderDamage(struct ANativeWindow* window,unsigned generation,const uint32_t* pixels,
    int w,int h,const AndroidDamage_t* damage,int mode,Viewport_t* presented);
void OsAndroid_RenderClose(void);
#endif
