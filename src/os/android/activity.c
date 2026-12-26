/*
 * This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * SurfaceView/JNI host. UI callbacks copy state under lock; only the
 * worker touches VM state. One game session owns the :engine process.
 */
#include "android_internal.h"
#include "bgi/engine.h"
#include "renderer.h"
#include "storage_settings.h"
#include "bgi/crash.h"
#include "bgi/os_posix.h"
#include "bgi/strutil.h"
#include "bgi/version.h"
#include <android/log.h>
#include <android/native_window_jni.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

AndroidHost_t* gAndroidHost;
/* Kept until process exit, so late lifecycle callbacks cannot use freed state. */
static AndroidHost_t* gHost;

static int gLogFd = -1;
static pthread_mutex_t gLogLock = PTHREAD_MUTEX_INITIALIZER;
static size_t gLogBytes;
static long long gSessionEpoch;

void OsAndroid_Log(const char* text)
{
	__android_log_write(ANDROID_LOG_INFO, "OpenBGI", text);
    pthread_mutex_lock(&gLogLock);
    if(gLogFd >= 0) {
        size_t length = strlen(text);
        if(gLogBytes + length > 2 * 1024 * 1024) {
            ftruncate(gLogFd, 0); lseek(gLogFd, 0, SEEK_SET); gLogBytes = 0;
        }
        write(gLogFd, text, length); write(gLogFd, "\n", 1);
        gLogBytes += length + 1;
    }
    pthread_mutex_unlock(&gLogLock);
}

static void RunReport(const char* field,const char* value)
{
    char line[352];
    snprintf(line,sizeof line,"Run %lld %s: %s",gSessionEpoch,field,value);
    OsAndroid_Log(line);
}

int OsAndroid_ApplyCapabilities(void)
{
    AndroidHost_t* host = gAndroidHost;
    if(!host || !host->hasLaunchPlan || host->run) return 0;
    if(!host->specifiedCaps && !host->displayMask) return !host->enabledCaps;
    if(!Engine_ApplyCapabilities(host->specifiedCaps,host->enabledCaps,host->displayMask)) return 0;
    char line[192];
    snprintf(line,sizeof line,"base=%s explicit=%#x displayEvidence=%#x modes=%d se=%d metrics=%d reversed=%d sprite=%d",
        gEngine->name,host->specifiedCaps,host->displayMask,gEngine->screenModes,gEngine->seSlots,
        gEngine->richTextMetrics,gEngine->textLayoutQueryReversed,gEngine->spriteBitmapQuery);
    RunReport("capabilities",line);
    return 1;
}

void OsAndroid_ReportVm(int final)
{
    static uint64_t next;
    char program[65], where[144];
    uint32_t ip,opcode;
    if(!final){
        uint64_t now=OsAndroid_MonotonicNs();
        if(now<next)return;
        next=now+UINT64_C(4000000000);
    }
    if(OsAndroid_LastInstruction(program,sizeof program,&ip,&opcode)){
        const char* encoding=gTextEncoding==TEXT_BIG5?"big5":gTextEncoding==TEXT_GBK?"gbk":
            gTextEncoding==TEXT_UTF8?"utf8":"sjis";
        RunReport("profile",gEngine->name);
        RunReport("encoding",encoding);
        snprintf(where,sizeof where,"%s +0x%x (opcode $%X)",program,(unsigned)ip,(unsigned)opcode);
        RunReport("program",where);
    }
}

void OsAndroid_ReportError(const char* body)
{
    const char* opcode=strstr(body,"Instruction No. [ $");
    unsigned number;
    char value[20];
    if(opcode && sscanf(opcode,"Instruction No. [ $%x ]",&number)==1){
        snprintf(value,sizeof value,"$%X",number);
        RunReport("script-error",value);
    }else RunReport("script-error","no opcode");
}


static void* RunEngine(void* context)
{
    AndroidHost_t* host = context;
    JNIEnv* env = NULL;
    int destroyed;
    pthread_setname_np(pthread_self(), "OpenBGI-VM");
    OsAndroid_CrashThread();
    pthread_mutex_lock(&host->lock);
    while(!host->window && !host->destroyed)
        pthread_cond_wait(&host->changed, &host->lock);
    destroyed = host->destroyed;
    pthread_mutex_unlock(&host->lock);
    gAndroidHost = host;
    if(!destroyed)
    {
        if(OS_Init())
        {
            char status[20];
            int code;
            OsAndroid_ConfigureUploads();
            if(host->run) code=host->run(host);
            else {
                char options[224];
                OsAndroid_Log("Engine: OpenBGI Android");
                if(OsAndroid_EngineOptions(options, sizeof options)) {
                    code=Engine_Main(options);
                    OsAndroid_ReportVm(1);
                } else {
                    OsAndroid_Log("Invalid or truncated engine launch options; startup stopped.");
                    code=1;
                }
            }
            snprintf(status,sizeof status,"%d",code);
            RunReport("exit",status);
            OS_Shutdown();
            OsAndroid_RenderClose();
        }
        else {
            RunReport("exit","storage initialization failed");
            OsAndroid_Log("Could not open the app's game or configuration directory.");
        }
    }
    if(host->backend) {
        OsAndroid_CrashSetCompareImages(NULL,NULL);
        dlclose(host->backend);
    }
    gAndroidHost = NULL;
    pthread_mutex_lock(&host->lock);
    host->exited = 1;
    pthread_mutex_unlock(&host->lock);
    if((*host->vm)->AttachCurrentThread(host->vm, &env, NULL) == JNI_OK)
    {
        (*env)->CallVoidMethod(env, host->activity, host->engineFinished);
        if(!(*env)->ExceptionCheck(env))
        {
            (*host->vm)->DetachCurrentThread(host->vm);
            return NULL; /* Java finishes the Activity then terminates this process. */
        }
        (*env)->ExceptionDescribe(env);
        (*env)->ExceptionClear(env);
        (*host->vm)->DetachCurrentThread(host->vm);
    }
    _exit(0);
    return NULL;
}

JNIEXPORT void JNICALL Java_org_openbgi_port_GameActivity_nativeFontFamily(JNIEnv* env,jobject activity,jstring family)
{
    (void)activity;
    const char* value=(*env)->GetStringUTFChars(env,family,NULL);
    if(!value)return;
    OsPosix_SetFontFamily(value);
    int enabled=value[0]!=0;
    (*env)->ReleaseStringUTFChars(env,family,value);
    OsAndroid_Log(enabled?"Translation font override enabled":"Using script font selection");
}

static int InitWindowEvent(pthread_cond_t* changed)
{
    pthread_condattr_t attr;
    if(pthread_condattr_init(&attr) != 0)
        return 0;
    int ok = pthread_condattr_setclock(&attr, CLOCK_MONOTONIC) == 0 &&
        pthread_cond_init(changed, &attr) == 0;
    pthread_condattr_destroy(&attr);
    return ok;
}

/* Bound modified-UTF-8 bytes before acquiring/copying; the plan validator
 * below accepts ASCII only, including rejecting Java's encoded NUL. */
static int CopyPlanString(JNIEnv* env,jstring value,char* out,size_t size)
{
    if(!value) return 0;
    jsize length=(*env)->GetStringUTFLength(env,value);
    if((*env)->ExceptionCheck(env) || length<0 || (size_t)length>=size) return 0;
    const char* text=(*env)->GetStringUTFChars(env,value,NULL);
    if(!text) return 0;
    memcpy(out,text,(size_t)length+1);
    (*env)->ReleaseStringUTFChars(env,value,text);
    return 1;
}

JNIEXPORT jboolean JNICALL Java_org_openbgi_port_GameActivity_nativeCreate(
    JNIEnv* env, jobject activity, jstring internalPath, jstring externalPath, jint scaleMode, jlong sessionEpoch, jboolean upstream,
    jstring plannedProfile, jstring plannedEncoding, jstring plannedLanguage, jstring plannedProduct,
    jint specifiedCaps, jint enabledCaps, jint displayMask)
{
    AndroidHost_t* host;
    pthread_t worker;
    const char* internal;
    const char* external;
    jclass cls;
    char profile[32], encoding[16], language[3], product[64];
    if(gHost || !internalPath || !externalPath ||
        (upstream && (specifiedCaps || enabledCaps || displayMask)) ||
        !CopyPlanString(env,plannedProfile,profile,sizeof profile) ||
        !CopyPlanString(env,plannedEncoding,encoding,sizeof encoding) ||
        !CopyPlanString(env,plannedLanguage,language,sizeof language) ||
        !CopyPlanString(env,plannedProduct,product,sizeof product) ||
        strspn(product,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-")!=strlen(product) ||
        !OsAndroid_ValidateLaunchPlan(profile,encoding,language,upstream!=JNI_FALSE)) return JNI_FALSE;
    gSessionEpoch=(long long)sessionEpoch;
    internal = (*env)->GetStringUTFChars(env, internalPath, NULL);
    if(!internal) return JNI_FALSE;
    external = (*env)->GetStringUTFChars(env, externalPath, NULL);
    if(!external) { (*env)->ReleaseStringUTFChars(env, internalPath, internal); return JNI_FALSE; }
    pthread_mutex_lock(&gLogLock);
    if(gLogFd < 0 && internal) {
        char dir[4096], current[4096], previous[4096];
        snprintf(dir, sizeof dir, "%s/logs", internal);
        mkdir(dir, 0700);
        snprintf(current, sizeof current, "%s/logs/engine-current.txt", internal);
        snprintf(previous, sizeof previous, "%s/logs/engine-previous.txt", internal);
        rename(current, previous);
        snprintf(dir, sizeof dir, "%s/logs", internal);
        OsAndroid_CrashInstall(dir);
        gLogFd = open(current, O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0600);
        if(gLogFd >= 0) {
            dup2(gLogFd, STDERR_FILENO);
            setvbuf(stderr, NULL, _IONBF, 0);
        }
    }
    pthread_mutex_unlock(&gLogLock);

    OsAndroid_ClockSetResumed(0);
    host = calloc(1, sizeof *host);
    if(!host) goto failed;
    strcpy(host->plannedProfile,profile);
    strcpy(host->plannedEncoding,encoding);
    strcpy(host->plannedLanguage,language);
    strcpy(host->plannedProduct,product);
    host->specifiedCaps=specifiedCaps;
    host->enabledCaps=enabledCaps;
    host->displayMask=displayMask;
    host->hasLaunchPlan=1;
    if(pthread_mutex_init(&host->lock, NULL) != 0) goto freeHost;
    if(!InitWindowEvent(&host->changed))
    { pthread_mutex_destroy(&host->lock); goto freeHost; }
    if(upstream) {
        host->backend=dlopen("libopenbgi_compare.so",RTLD_NOW|RTLD_LOCAL);
        if(host->backend) {
            void* entry=dlsym(host->backend,"OsAndroid_RunUpstream");
            memcpy(&host->run,&entry,sizeof host->run);
            if(entry) OsAndroid_CrashSetCompareImages(dlsym(host->backend,"OpenBGI_ApiVersion"),entry);
        }
        if(!host->run) {
            OsAndroid_Log("Could not load the upstream engine bridge.");
            pthread_cond_destroy(&host->changed);
            pthread_mutex_destroy(&host->lock);
            goto freeHost;
        }
    }
    (*env)->GetJavaVM(env, &host->vm);
    host->scaleMode = scaleMode>=0 && scaleMode<=2 ? scaleMode : 0;
    host->activity = (*env)->NewGlobalRef(env, activity);
    cls = (*env)->GetObjectClass(env, activity);
    host->engineFinished = (*env)->GetMethodID(env, cls, "engineFinished", "()V");
    host->messageBox = (*env)->GetMethodID(env, cls, "showMessageBox", "([B[BII)V");
    host->editCommand = (*env)->GetMethodID(env, cls, "editCommand", "(IIIIIII[B)V");
    host->inputDialog = (*env)->GetMethodID(env, cls, "showInputDialog", "(II[B[[B[[B[I[IIIZ)V");
    (*env)->DeleteLocalRef(env, cls);
    snprintf(host->internal, sizeof host->internal, "%s", internal);
    snprintf(host->external, sizeof host->external, "%s", external);
    if(!host->activity || !host->engineFinished || !host->messageBox || !host->editCommand || !host->inputDialog || pthread_create(&worker, NULL, RunEngine, host) != 0)
    {
        if(host->activity) (*env)->DeleteGlobalRef(env, host->activity);
        pthread_cond_destroy(&host->changed);
        pthread_mutex_destroy(&host->lock);
        goto freeHost;
    }
    gHost = host;
    pthread_detach(worker);
    (*env)->ReleaseStringUTFChars(env, internalPath, internal);
    (*env)->ReleaseStringUTFChars(env, externalPath, external);
    OsAndroid_Log("SurfaceView/JNI engine host started.");
    return JNI_TRUE;
freeHost:
    if(host->backend) {
        OsAndroid_CrashSetCompareImages(NULL,NULL);
        dlclose(host->backend);
    }
    free(host);
failed:
    (*env)->ReleaseStringUTFChars(env, internalPath, internal);
    (*env)->ReleaseStringUTFChars(env, externalPath, external);
    OsAndroid_Log("Could not start the engine thread.");
    RunReport("exit","engine thread initialization failed");
    return JNI_FALSE;
}

JNIEXPORT void JNICALL Java_org_openbgi_port_GameActivity_nativeSurface(JNIEnv* env, jobject activity, jobject surface)
{
    ANativeWindow* window;
    AndroidHost_t* host = gHost;
    BGI_UNUSED(activity);
    if(!host) return;
    window = surface ? ANativeWindow_fromSurface(env, surface) : NULL;
    pthread_mutex_lock(&host->lock);
    if(host->window) ANativeWindow_release(host->window);
    host->window = window;
    host->redraw++;
    host->inputCount = 0;
    host->inputReset = 1;
    pthread_cond_broadcast(&host->changed);
    pthread_mutex_unlock(&host->lock);
}

/* Choreographer only grants frame tokens. The worker owns EGL and the canvas. */
JNIEXPORT jint JNICALL Java_org_openbgi_port_GameActivity_nativeAudioStatus(JNIEnv* env,jobject activity)
{
    (void)env;(void)activity;
    return OsAndroid_AudioStatus();
}

JNIEXPORT jint JNICALL Java_org_openbgi_port_GameActivity_nativeMovieStatus(JNIEnv* env,jobject activity)
{
    (void)env;(void)activity;return OsAndroid_MovieStatus();
}

JNIEXPORT void JNICALL Java_org_openbgi_port_GameActivity_nativeVsync(JNIEnv* env,jobject activity)
{
    AndroidHost_t* host=gHost;
    BGI_UNUSED(env);BGI_UNUSED(activity);
    if(!host)return;
    pthread_mutex_lock(&host->lock);
    if(host->resumed && !host->destroyed && host->window) {
        ++host->frameSerial;
        if(host->run) pthread_cond_broadcast(&host->changed);
    }
    pthread_mutex_unlock(&host->lock);
}

JNIEXPORT void JNICALL Java_org_openbgi_port_GameActivity_nativeState(JNIEnv* env, jobject activity, jboolean resumed, jboolean focused)
{
    AndroidHost_t* host = gHost;
    BGI_UNUSED(env); BGI_UNUSED(activity);
    if(!host) return;
    OsAndroid_AudioForeground(resumed);
    OsAndroid_MovieForeground(resumed);
    OsAndroid_ClockSetResumed(resumed);
    pthread_mutex_lock(&host->lock);
    if(host->resumed != resumed) OsAndroid_Log(resumed ? "Host running" : "Host paused");
    host->resumed = resumed;
    host->focused = focused;
    if(!resumed || !focused) { host->inputCount = 0; host->inputReset = 1; }
    pthread_cond_broadcast(&host->changed);
    pthread_mutex_unlock(&host->lock);
}

JNIEXPORT void JNICALL Java_org_openbgi_port_GameActivity_nativeDestroy(JNIEnv* env, jobject activity)
{
    AndroidHost_t* host = gHost;
    BGI_UNUSED(env); BGI_UNUSED(activity);
    if(!host) return;
    OsAndroid_AudioForeground(0);
    OsAndroid_MovieForeground(0);
    pthread_mutex_lock(&host->lock);
    host->destroyed = 1;
    host->inputCount = 0;
    if(host->window) { ANativeWindow_release(host->window); host->window = NULL; }
    pthread_cond_broadcast(&host->changed);
    pthread_mutex_unlock(&host->lock);
}

/* Coalesce moves, never silently drop a key/button release on overflow. */
static void QueueInput(AndroidInputEvent_t event)
{
    AndroidHost_t* host = gHost;
    unsigned i;
    if(!host) return;
    pthread_mutex_lock(&host->lock);
    if(host->destroyed || !host->resumed || !host->focused) goto done;
    if(event.type == AINPUT_EVENT_TYPE_MOTION && event.action == ANDROID_POINTER_MOVE &&
        host->inputCount && host->input[host->inputCount - 1].type == AINPUT_EVENT_TYPE_MOTION &&
        host->input[host->inputCount - 1].action == ANDROID_POINTER_MOVE)
    { host->input[host->inputCount - 1] = event; goto done; }
    if(host->inputCount == ANDROID_INPUT_CAPACITY)
    {
        for(i = 0; i < host->inputCount; ++i)
            if(host->input[i].type == AINPUT_EVENT_TYPE_MOTION && host->input[i].action == ANDROID_POINTER_MOVE) break;
        if(i < host->inputCount)
        {
            memmove(host->input + i, host->input + i + 1, (host->inputCount - i - 1) * sizeof event);
            host->inputCount--;
        }
        else { host->inputCount = 0; host->inputReset = 1; }
    }
    host->input[host->inputCount++] = event;
    pthread_cond_signal(&host->changed);
done:
    pthread_mutex_unlock(&host->lock);
}

JNIEXPORT void JNICALL Java_org_openbgi_port_GameActivity_nativeKey(JNIEnv* env, jobject activity, jint action, jint key, jint repeat)
{
    AndroidInputEvent_t e = {0};
    BGI_UNUSED(env); BGI_UNUSED(activity);
    e.type = AINPUT_EVENT_TYPE_KEY; e.action = action; e.key = key; e.repeat = repeat != 0;
    QueueInput(e);
}

JNIEXPORT void JNICALL Java_org_openbgi_port_GameActivity_nativePointer(JNIEnv* env, jobject activity,
    jint action, jint button, jfloat x, jfloat y, jfloat wheel, jint width, jint height)
{
    AndroidInputEvent_t e = {0};
    BGI_UNUSED(env); BGI_UNUSED(activity);
    e.type = AINPUT_EVENT_TYPE_MOTION; e.action = action; e.key = button;
    e.x = x; e.y = y; e.wheel = wheel; e.width = width; e.height = height;
    QueueInput(e);
}

/* Attach only for the duration of a platform service; UI methods post their
 * work, so the worker never holds the host lock across a Java call. */
JNIEnv* OsAndroid_GetEnv(int* attached)
{
    JNIEnv* env = NULL;
    AndroidHost_t* host = gAndroidHost;
    *attached = 0;
    if(!host) return NULL;
    if((*host->vm)->GetEnv(host->vm, (void**)&env, JNI_VERSION_1_6) == JNI_OK) return env;
    if((*host->vm)->AttachCurrentThread(host->vm, &env, NULL) != JNI_OK) return NULL;
    *attached = 1;
    return env;
}

void OsAndroid_ReleaseEnv(int attached)
{
    if(attached) (*gAndroidHost->vm)->DetachCurrentThread(gAndroidHost->vm);
}

JNIEXPORT void JNICALL Java_org_openbgi_port_GameActivity_nativeDialogResult(JNIEnv* env, jobject activity, jint serial, jint result)
{
    AndroidHost_t* host = gHost;
    BGI_UNUSED(env); BGI_UNUSED(activity);
    if(!host) return;
    pthread_mutex_lock(&host->lock);
    if(host->dialogPending && host->dialogSerial == (unsigned)serial)
    {
        host->dialogResult = result;
        host->dialogPending = 0;
        pthread_cond_broadcast(&host->changed);
    }
    pthread_mutex_unlock(&host->lock);
}

JNIEXPORT void JNICALL Java_org_openbgi_port_GameActivity_nativeEditChanged(JNIEnv* env, jobject activity,
    jbyteArray text, jint revision, jboolean ime)
{
    AndroidHost_t* host = gHost;
    jsize n;
    BGI_UNUSED(activity);
    if(!host) return;
    n = text ? (*env)->GetArrayLength(env, text) : 0;
    if(n >= (jsize)sizeof host->editText) return;
    pthread_mutex_lock(&host->lock);
    if(!host->destroyed && host->editRevision == revision && (!host->editLimit || n <= host->editLimit))
    {
        if(text) {
            (*env)->GetByteArrayRegion(env, text, 0, n, (jbyte*)host->editText);
            host->editText[n] = 0;
        }
        host->editIme = ime;
    }
    pthread_mutex_unlock(&host->lock);
}

JNIEXPORT void JNICALL Java_org_openbgi_port_GameActivity_nativeInputResult(JNIEnv* env, jobject activity,
    jint serial, jobjectArray values, jint month, jint day)
{
    AndroidHost_t* host = gHost;
    char fields[4][256] = {{0}};
    int i, count = values ? (*env)->GetArrayLength(env, values) : 0;
    BGI_UNUSED(activity);
    if(!host || count > 4) return;
    for(i = 0; i < count; ++i)
    {
        jbyteArray bytes = (*env)->GetObjectArrayElement(env, values, i);
        jsize n = bytes ? (*env)->GetArrayLength(env, bytes) : 256;
        if(n >= 256) { if(bytes) (*env)->DeleteLocalRef(env, bytes); return; }
        (*env)->GetByteArrayRegion(env, bytes, 0, n, (jbyte*)fields[i]);
        (*env)->DeleteLocalRef(env, bytes);
    }
    pthread_mutex_lock(&host->lock);
    if(host->dialogPending && host->dialogSerial == (unsigned)serial && (!values || count == host->formCount))
    {
        int valid = values != NULL;
        for(i = 0; i < count; ++i)
            if((int)strlen(fields[i]) > host->formLimits[i]) valid = 0;
        if(count == 4 && (month < 0 || month > 11 || day < 0 || day > 30)) valid = 0;
        if(valid) memcpy(host->formText, fields, sizeof fields);
        host->formMonth = month; host->formDay = day;
        host->dialogResult = valid;
        host->dialogPending = 0;
        pthread_cond_broadcast(&host->changed);
    }
    pthread_mutex_unlock(&host->lock);
}
