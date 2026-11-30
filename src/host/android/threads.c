/* SPDX-License-Identifier: GPL-2.0-only */
#include "openbgi.h"

#if OPENBGI_API_MINOR >= 1
#include "bgi/os.h"
#include <pthread.h>
#include <stdlib.h>

static void* Start(void* user, void (*fn)(void*), void* arg)
{
    (void)user;
    return OS_ThreadStart(fn, arg, OS_PRIO_NORMAL);
}

static void Join(void* user, void* thread)
{
    (void)user;
    OS_ThreadJoin(thread);
}

static void* NewLock(void* user)
{
    (void)user;
    pthread_mutex_t* lock = malloc(sizeof *lock);
    if(lock && pthread_mutex_init(lock, NULL) != 0) {
        free(lock);
        return NULL;
    }
    return lock;
}

static void FreeLock(void* user, void* lock)
{
    (void)user;
    if(lock) {
        pthread_mutex_destroy(lock);
        free(lock);
    }
}

static void Lock(void* user, void* lock)
{
    (void)user;
    pthread_mutex_lock(lock);
}

static void Unlock(void* user, void* lock)
{
    (void)user;
    pthread_mutex_unlock(lock);
}

static void* NewSignal(void* user)
{
    (void)user;
    pthread_cond_t* signal = malloc(sizeof *signal);
    if(signal && pthread_cond_init(signal, NULL) != 0) {
        free(signal);
        return NULL;
    }
    return signal;
}

static void FreeSignal(void* user, void* signal)
{
    (void)user;
    if(signal) {
        pthread_cond_destroy(signal);
        free(signal);
    }
}

static void Wait(void* user, void* signal, void* lock)
{
    (void)user;
    pthread_cond_wait(signal, lock);
}

static void Wake(void* user, void* signal, int all)
{
    (void)user;
    if(all)
        pthread_cond_broadcast(signal);
    else
        pthread_cond_signal(signal);
}

const OpenBGI_Threads_t AndroidHostThreads = {
    .size = sizeof AndroidHostThreads,
    .start = Start, .join = Join,
    .lockNew = NewLock, .lockFree = FreeLock, .lock = Lock, .unlock = Unlock,
    .signalNew = NewSignal, .signalFree = FreeSignal, .wait = Wait, .wake = Wake,
};
#endif
