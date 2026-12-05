/*
 * This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Repeated layered portraits often request the same decoded images through
 * Loader_QueueFile, bypassing the script-controlled bitmap file cache. Keep a
 * small LRU of successful CBG results. Comparing all input bytes makes loose
 * file replacements, archive reloads and different games safe without relying
 * on names, timestamps or a collision-prone content hash.
 */
#include "bgi/codec.h"
#include "bgi/os.h"

#define CBG_CACHE_MAX (64u * 1024u * 1024u)
#define CBG_CACHE_ENTRIES 16

typedef struct CbgCacheEntry
{
    struct CbgCacheEntry* next;
    size_t cost;
    uint32_t sourceSize, decodedSize;
    unsigned refs, epoch;
    int done, ok;
    uint8_t data[]; // compressed source, followed by decoder-written bytes
} CbgCacheEntry_t;

static CbgCacheEntry_t *gEntries, *gPending;
static size_t gLimit, gUsed;
static unsigned gCount;
/* Created on the VM thread before launching any image jobs; retained for
 * the process lifetime. Decoding itself never holds this lock. */
static OsLock_t* gCacheLock;
static OsEvent_t* gDecoded;
static unsigned gEpoch;
static void Lock(void){if(gCacheLock)OS_LockEnter(gCacheLock);}
static void Unlock(void){if(gCacheLock)OS_LockLeave(gCacheLock);}

static void Release(CbgCacheEntry_t* entry)
{
    if(--entry->refs == 0)
    {
        gUsed -= entry->cost;
        --gCount;
        free(entry);
    }
}

static void EvictOldest(void)
{
    CbgCacheEntry_t **p = &gEntries, *entry;
    while((*p)->next) p = &(*p)->next;
    entry = *p;
    *p = NULL;
    Release(entry);
}

static void Clear(void)
{
    while(gEntries) EvictOldest();
    ++gEpoch;
}

void BGI_CbgCacheClear(void)
{
    Lock();Clear();Unlock();
}

void BGI_CbgCacheSetLimit(size_t bytes)
{
    if(!gCacheLock)
    {
        gCacheLock = OS_LockCreate();
        if(gCacheLock)
            gDecoded = OS_EventCreate();
    }
    Lock();Clear();
    gLimit = gDecoded ? BGI_MIN(bytes, CBG_CACHE_MAX) : 0;
    Unlock();
}

static int Matches(const CbgCacheEntry_t* entry, const void* src, uint32_t srcSize)
{
    return entry->sourceSize == srcSize && !memcmp(entry->data, src, srcSize);
}

unsigned BGI_CbgCacheEpoch(void)
{
    Lock();
    unsigned epoch = gEpoch;
    Unlock();
    return epoch;
}

static uint32_t DecodeCached(const void* src, uint32_t srcSize, void* dst, const unsigned* epoch)
{
    const CbgHeader_t* h = (const CbgHeader_t*)src;
    CbgCacheEntry_t **p, *entry;
    uint64_t decoded, cost;
    uint32_t bpp, result;

    if(srcSize < sizeof *h || !BGI_IsCbg(src))
        return BGI_CbgDecode(src, dst);
    bpp = h->bpp & 0xffffu;
    if(bpp != 8 && bpp != 24 && bpp != 32)
        return BGI_CbgDecode(src, dst);
    decoded = 16u + (uint64_t)h->width * h->height * (bpp >> 3);
    cost = sizeof(CbgCacheEntry_t) + (uint64_t)srcSize + decoded;
    Lock();
    if(cost > gLimit || (epoch && *epoch != gEpoch))
    {
        Unlock();
        return BGI_CbgDecode(src, dst);
    }

    for(p = &gEntries; (entry = *p) != NULL; p = &entry->next)
        if(Matches(entry, src, srcSize))
        {
            *p = entry->next;
            entry->next = gEntries;
            gEntries = entry;
            memcpy(dst, entry->data + srcSize, entry->decodedSize);
            Unlock();
            return 0;
        }

    for(entry = gPending; entry; entry = entry->next)
        if(entry->epoch == gEpoch && Matches(entry, src, srcSize))
        {
            ++entry->refs;
            while(!entry->done)
                OS_EventWait(gDecoded, gCacheLock);
            int ok = entry->ok;
            if(ok)
                memcpy(dst, entry->data + srcSize, entry->decodedSize);
            Release(entry);
            Unlock();
            return ok ? 0 : BGI_CbgDecode(src, dst);
        }

    // Cache and pending results share the same allocation budget.
    while(gEntries && (gUsed > gLimit - cost || gCount >= CBG_CACHE_ENTRIES))
        EvictOldest();
    entry = gUsed <= gLimit - cost && gCount < CBG_CACHE_ENTRIES ? malloc((size_t)cost) : NULL;
    if(!entry)
    {
        Unlock();
        return BGI_CbgDecode(src, dst);
    }
    *entry = (CbgCacheEntry_t){.next = gPending, .cost = (size_t)cost, .sourceSize = srcSize,
        .decodedSize = (uint32_t)decoded, .epoch = gEpoch, .refs = 1};
    memcpy(entry->data, src, srcSize);
    gPending = entry;
    gUsed += entry->cost;
    ++gCount;
    Unlock();

    result = BGI_CbgDecode(src, dst);
    if(result == 0)
        memcpy(entry->data + srcSize, dst, entry->decodedSize);

    Lock();
    for(p = &gPending; *p != entry; p = &(*p)->next)
        ;
    *p = entry->next;
    entry->ok = result == 0;
    entry->done = 1;
    if(entry->ok && entry->epoch == gEpoch)
    {
        entry->next = gEntries;
        gEntries = entry;
    }
    else
        Release(entry);
    OS_EventSignalAll(gDecoded);
    Unlock();
    return result;
}

uint32_t BGI_CbgDecodeCached(const void* src, uint32_t srcSize, void* dst)
{
    return DecodeCached(src, srcSize, dst, NULL);
}

uint32_t BGI_CbgDecodeCachedAtEpoch(const void* src, uint32_t srcSize, void* dst, unsigned epoch)
{
    return DecodeCached(src, srcSize, dst, &epoch);
}
