/* SPDX-License-Identifier: GPL-2.0-only
 * Background image reads and CBG decoding. Only immutable codec input,
 * private file/output buffers and the locked CBG cache reach the worker.
 * Archive lookup, VM waits, file-cache updates and bitmap creation stay
 * on the VM thread. Unsupported formats retain the existing loader path.
 */
#include "bgi/file.h"
#include "bgi/codec.h"
#include "bgi/version.h"
#ifdef BGI_ANDROID
#include "bgi/crash.h"
#endif

struct BitmapJob {
    BitmapJob_t* next;
    FileView_t view;
    OsThread_t* worker;
    uint8_t* output;
    uint32_t bytes,done;
    uint32_t readMs,decodeMs;
    uint16_t width,height;
    char name[0x104];
    int reported;
    EngineGen_t generation;
    unsigned users, requests, epoch;
#if defined(BGI_POSIX) && !defined(BGI_WASM)
    OsFileStamp_t stamp;
#endif
};

/* Jobs are linked and reference-counted on the VM thread. Workers publish
 * their result once; only the last wait joins and releases the job. */
static BitmapJob_t* gJobs;

int Loader_CheckBitmapPreload(const char* arc, const char* name)
{
    RawImageHeader_t header;
    return LoadFileRangeDecoded(&header, arc, name, 0, sizeof header) == 0 &&
        (BGI_IsCbg(&header) || header.bpp % 8 == 0);
}

static void Decode(void* context)
{
    BitmapJob_t* job=context;
    uint8_t* raw = BGI_Calloc((size_t)job->view.size + 0x30);
    uint32_t start=OS_TicksMs();
#ifdef BGI_ANDROID
    OsAndroid_CrashThread();
#endif
    uint32_t read=File_Read(&job->view.file,raw,job->view.size);
    job->readMs=OS_TicksMs()-start;start=OS_TicksMs();
    if(read!=job->view.size)
        job->bytes=0xffffffffu;
    else if(BGI_CbgDecodeCachedAtEpoch(raw,job->view.size,job->output,job->epoch)!=0) {
        if(job->generation < GEN_1_69_472) {
            memcpy(job->output,raw,job->view.size);
            job->bytes=job->view.size; // legacy LoadFile leaves bad CBG stored
        } else job->bytes=0xffffffffu;
    }
    job->decodeMs=OS_TicksMs()-start;
    BGI_Free(raw);
    File_Close(&job->view.file);
    __atomic_store_n(&job->done,1,__ATOMIC_RELEASE);
}

#if defined(BGI_POSIX) && !defined(BGI_WASM)
static int SameStamp(const OsFileStamp_t* a, const OsFileStamp_t* b)
{
    return a->device == b->device && a->inode == b->inode && a->size == b->size && a->offset == b->offset &&
        a->inflatedId == b->inflatedId &&
        a->modifiedSec == b->modifiedSec && a->modifiedNs == b->modifiedNs &&
        a->changedSec == b->changedSec && a->changedNs == b->changedNs;
}

static BitmapJob_t* FindPending(const FileView_t* view, const OsFileStamp_t* stamp,
    EngineGen_t generation, unsigned epoch)
{
    for(BitmapJob_t* job = gJobs; job; job = job->next)
        if(job->epoch == epoch && job->generation == generation && job->view.offset == view->offset &&
            job->view.size == view->size && SameStamp(&job->stamp, stamp) &&
            !__atomic_load_n(&job->done, __ATOMIC_ACQUIRE))
            return job;
    return NULL;
}
#endif

BitmapJob_t* Loader_StartBitmap(const char* arc, const char* name)
{
    FileView_t view;
    CbgHeader_t header;
    BitmapJob_t* job;
    uint64_t decoded,capacity;
    uint32_t bpp,storedLimit;
    EngineGen_t generation = gEngine->gen;
    int legacy=generation<GEN_1_69_472;
    if(!Loader_IsRunning() || !LoadFile_OpenView(&view,arc,name))return NULL;
    unsigned epoch = BGI_CbgCacheEpoch();
#if defined(BGI_POSIX) && !defined(BGI_WASM)
    OsFileStamp_t stamp = {0};
    if(OsPosix_FileStamp(view.file.h, &stamp) && (job = FindPending(&view, &stamp, generation, epoch)))
    {
        File_Close(&view.file);
        ++job->users;
        ++job->requests;
        return job;
    }
#endif
    if(view.size<sizeof header || File_Read(&view.file,&header,sizeof header)!=sizeof header ||
        !BGI_IsCbg(&header))goto fallback;
    bpp=header.bpp&0xffffu;
    if(bpp!=8 && bpp!=24 && bpp!=32)goto fallback;
    decoded=16u+(uint64_t)header.width*header.height*(!legacy && bpp==24?4:bpp/8);
    /* Small buttons stay inline: avoid starting a worker for cheap loads. */
    if(!header.width || !header.height || decoded<1024*1024 || decoded>UINT32_MAX-0x30u)goto fallback;
    capacity=decoded>view.size?decoded:view.size;
    storedLimit=generation<=GEN_1_69_472?40u*1024*1024:
        generation<=GEN_1_494?48u*1024*1024:64u*1024*1024;
    if(!legacy && view.size>storedLimit)goto fallback;
    if(!File_Seek(&view.file,view.offset))goto fallback;
    job=BGI_Calloc(sizeof *job);job->view=view;job->generation=generation;
    job->users=job->requests=1;job->epoch=epoch;
#if defined(BGI_POSIX) && !defined(BGI_WASM)
    job->stamp=stamp;
#endif
    job->width=header.width;job->height=header.height;
    snprintf(job->name,sizeof job->name,"%s",name);
    job->bytes=(uint32_t)decoded;
    job->output=BGI_Calloc((size_t)capacity+0x30);
    job->next=gJobs;
    gJobs=job;
    job->worker=OS_ThreadStart(Decode,job,OS_PRIO_NORMAL);
    if(!job->worker)Decode(job); // thread creation failure keeps loading functional
    return job;
fallback:
    File_Close(&view.file);
    return NULL;
}

int Loader_PollBitmap(BitmapJob_t* job, uint8_t** dst, uint32_t* size)
{
    if(!__atomic_load_n(&job->done,__ATOMIC_ACQUIRE))return 0;
    if(!job->reported) {
        job->reported=1;
        fprintf(stderr,"bgi: background bitmap %s: %ux%u, read %u ms, decode/cache %u ms, requests %u\n",
            job->name,(unsigned)job->width,(unsigned)job->height,job->readMs,job->decodeMs,job->requests);
    }
    if(dst && !*dst && job->bytes!=0xffffffffu)
    {
        if(job->users==1)
        {
            *dst=job->output;
            job->output=NULL;
        }
        else
        {
            size_t padded=(size_t)job->bytes+0x30;
            *dst=BGI_Alloc(padded);
            memcpy(*dst,job->output,padded);
        }
    }
    *size=job->bytes;
    return 1;
}

void Loader_DestroyBitmap(BitmapJob_t* job)
{
    if(!job || --job->users)return;
    BitmapJob_t** link=&gJobs;
    while(*link!=job)link=&(*link)->next;
    *link=job->next;
    OS_ThreadJoin(job->worker);
    File_Close(&job->view.file);
    BGI_Free(job->output);
    BGI_Free(job);
}
