/* SPDX-License-Identifier: GPL-2.0-only */
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/system_properties.h>

#include "bgi/gfx/compositor.h"
#include "../../src/os/android/renderer.h"
#ifndef GPU_COMPARE_CPU_TEST
#include "../../src/os/android/android_internal.h"
#endif

void OsAndroid_Log(const char* text);
int __real_Engine_Main(const char* options);

typedef struct GpuTexture {
    GLsizei width, height;
    const uint8_t* rgba;
} GpuTexture_t;

typedef struct GpuFrame {
    const char* name;
    const uint8_t* reference;
    int count, uploads;
    GLint dst[8][4], draw[8][4];
} GpuFrame_t;

#include "gpu-compare-data.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static GLuint Compile(GLenum type, const GLchar* source)
{
    GLuint shader = glCreateShader(type);
    GLint ok = GL_FALSE;
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if(!ok) {
        char log[1024] = {0};
        glGetShaderInfoLog(shader, sizeof log, NULL, log);
        OsAndroid_Log(log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

static GLuint Program(const GLchar* fragmentSource)
{
    GLuint vert = Compile(GL_VERTEX_SHADER, vertexShader);
    GLuint frag = Compile(GL_FRAGMENT_SHADER, fragmentSource);
    GLuint program = 0;
    if(vert && frag) {
        GLint ok = GL_FALSE;
        program = glCreateProgram();
        glAttachShader(program, vert);
        glAttachShader(program, frag);
        glLinkProgram(program);
        glGetProgramiv(program, GL_LINK_STATUS, &ok);
        if(!ok) {
            char log[1024] = {0};
            glGetProgramInfoLog(program, sizeof log, NULL, log);
            OsAndroid_Log(log);
            glDeleteProgram(program);
            program = 0;
        }
    }
    if(vert) glDeleteShader(vert);
    if(frag) glDeleteShader(frag);
    return program;
}

typedef struct GpuCanvas {
    GLuint texture;
    GLint count, dst, draw;
} GpuCanvas_t;

/* Resources are owned by the test context and released when it is destroyed. */
static int CreateCanvas(GpuCanvas_t* canvas, int w, int h, int tw, int th, int layers)
{
    GLint maxTexture, maxLayers;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTexture);
    glGetIntegerv(GL_MAX_ARRAY_TEXTURE_LAYERS, &maxLayers);
    if(w > maxTexture || h > maxTexture || tw > maxTexture || th > maxTexture || layers > maxLayers)
        return 0;
    GLuint program = Program(fragmentShader);
    if(!program) return 0;
    glUseProgram(program);
    GLint atlas = glGetUniformLocation(program, "atlas");
    canvas->count = glGetUniformLocation(program, "count");
    canvas->dst = glGetUniformLocation(program, "dst[0]");
    canvas->draw = glGetUniformLocation(program, "draw[0]");
    GLint normalizedAlpha = glGetUniformLocation(program, "normalizedAlpha");
    if(atlas < 0 || canvas->count < 0 || canvas->dst < 0 || canvas->draw < 0 || normalizedAlpha < 0)
        return 0;

    GLuint source, target, fbo, vao;
    glActiveTexture(GL_TEXTURE0);
    glGenTextures(1, &source);
    glBindTexture(GL_TEXTURE_2D_ARRAY, source);
    glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_RGBA8UI, tw, th, layers);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenTextures(1, &target);
    canvas->texture = target;
    glBindTexture(GL_TEXTURE_2D, target);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8UI, w, h);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
    if(glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        return 0;

    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glViewport(0, 0, w, h);
    glDisable(GL_DITHER);
    glUniform1i(atlas, 0);
    glUniform1i(normalizedAlpha, 0);
    return glGetError() == GL_NO_ERROR;
}

static void DrawCommands(const GpuCanvas_t* canvas, int count, const GLint* dst, const GLint* draw)
{
    glUniform1i(canvas->count, count);
    glUniform4iv(canvas->dst, count, dst);
    glUniform4iv(canvas->draw, count, draw);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

static GLenum DrawAndRead(const GpuCanvas_t* canvas, int count, const GLint* dst, const GLint* draw,
    int w, int h, uint8_t* pixels)
{
    DrawCommands(canvas, count, dst, draw);
    glReadPixels(0, 0, w, h, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, pixels);
    return glGetError();
}

static int Replay(void)
{
    GpuCanvas_t canvas;
    if(!CreateCanvas(&canvas, WIDTH, HEIGHT, TEX_WIDTH, TEX_HEIGHT, COUNT(textures))) {
        OsAndroid_Log("GPU compare FAIL: cannot initialize the offline framebuffer");
        return 0;
    }
    uint8_t uploaded[COUNT(textures)] = {0};
    uint8_t pixels[WIDTH * HEIGHT * 4];
    int passed = 1;
    for(size_t i = 0; i < COUNT(frames); ++i) {
        const GpuFrame_t* frame = &frames[i];
        int uploads = 0;
        for(int k = 0; k < frame->count; ++k) {
            int layer = frame->draw[k][2];
            if(uploaded[layer]) continue;
            const GpuTexture_t* tex = &textures[layer];
            glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, layer, tex->width, tex->height, 1,
                GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, tex->rgba);
            uploaded[layer] = 1;
            ++uploads;
        }
        GLenum error = DrawAndRead(&canvas, frame->count, &frame->dst[0][0], &frame->draw[0][0], WIDTH, HEIGHT, pixels);
        if(error != GL_NO_ERROR) {
            char log[192];
            snprintf(log, sizeof log, "GPU compare FAIL: %s GL error 0x%x", frame->name, error);
            OsAndroid_Log(log);
            return 0;
        }
        int changed = 0;
        for(size_t p = 0; p < sizeof pixels; p += 4)
            changed += memcmp(pixels + p, frame->reference + p, 4) != 0;
        char log[192];
        int ok = changed == 0 && uploads == frame->uploads;
        snprintf(log, sizeof log, "GPU compare %s: %s different_pixels=%d uploads=%d expected=%d",
            ok ? "PASS" : "FAIL", frame->name, changed, uploads, frame->uploads);
        OsAndroid_Log(log);
        passed &= ok;
    }
    return passed;
}

typedef struct TestContext {
    EGLContext context;
    EGLSurface surface;
} TestContext_t;

static int OpenTestContext(EGLDisplay display, TestContext_t* test)
{
    static const EGLint configAttrs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE};
    static const EGLint contextAttrs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    static const EGLint surfaceAttrs[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
    EGLConfig config;
    EGLint configs = 0;
    if(!eglChooseConfig(display, configAttrs, &config, 1, &configs) || configs < 1)
        return 77;
    test->context = eglCreateContext(display, config, EGL_NO_CONTEXT, contextAttrs);
    if(test->context == EGL_NO_CONTEXT)
        return 77;
    test->surface = eglCreatePbufferSurface(display, config, surfaceAttrs);
    if(test->surface == EGL_NO_SURFACE ||
        !eglMakeCurrent(display, test->surface, test->surface, test->context))
        return 1;
    return 0;
}

static void CloseTestContext(EGLDisplay display, const TestContext_t* test)
{
    if(test->surface != EGL_NO_SURFACE) eglDestroySurface(display, test->surface);
    if(test->context != EGL_NO_CONTEXT) eglDestroyContext(display, test->context);
}

/* The synthetic test runs before the game opens its EGL window. */
static int RunOnce(void)
{
    if(eglGetCurrentContext() != EGL_NO_CONTEXT) {
        OsAndroid_Log("GPU compare FAIL: a rendering context is already current");
        return 1;
    }

    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if(display == EGL_NO_DISPLAY || !eglInitialize(display, NULL, NULL)) {
        OsAndroid_Log("GPU compare SKIP: no EGL display");
        return 77;
    }
    TestContext_t test = {EGL_NO_CONTEXT, EGL_NO_SURFACE};
    int code = eglBindAPI(EGL_OPENGL_ES_API) ? OpenTestContext(display, &test) : 77;
    if(code == 0) {
        const GLubyte* renderer = glGetString(GL_RENDERER);
        if(renderer) OsAndroid_Log((const char*)renderer);
        code = Replay() ? 0 : 1;
    } else {
        OsAndroid_Log(code == 77 ? "GPU compare SKIP: GLES3 is unavailable" :
            "GPU compare FAIL: could not activate the GLES3 pbuffer");
    }
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    CloseTestContext(display, &test);
    eglTerminate(display);
    eglReleaseThread();
    return code;
}

enum {
    LIVE_LIMIT = 8,
    LIVE_TEXTURE_BUDGET = 96 * 1024 * 1024,
    LIVE_BUFFER_BUDGET = 32 * 1024 * 1024
};

typedef struct LiveFrame {
    Bmp_t bitmaps[COMPOSITOR_FRAME_MAX_DRAWS];
    int slots[COMPOSITOR_FRAME_MAX_DRAWS];
    int layers, textureWidth, textureHeight;
    GLint dst[COMPOSITOR_FRAME_MAX_DRAWS][4], draw[COMPOSITOR_FRAME_MAX_DRAWS][4];
} LiveFrame_t;

static unsigned gLiveChecked, gLiveMismatched, gLiveSkipped;

static int DescribeLiveFrame(const CompositorFrame_t* frame, LiveFrame_t* live)
{
    for(int i = 0; i < frame->count; ++i) {
        const CompositorDraw_t* command = &frame->draws[i];
        Bmp_t bitmap;
        if(!Compositor_FrameBitmap(frame, i, &bitmap) || !bitmap.pixels ||
            bitmap.w <= 0 || bitmap.h <= 0 || bitmap.pitch < (int64_t)bitmap.w * 4)
            return 0;
        int layer = 0;
        while(layer < live->layers && live->slots[layer] != command->slot)
            ++layer;
        if(layer == live->layers) {
            live->slots[layer] = command->slot;
            live->bitmaps[layer] = bitmap;
            ++live->layers;
            if(bitmap.w > live->textureWidth) live->textureWidth = bitmap.w;
            if(bitmap.h > live->textureHeight) live->textureHeight = bitmap.h;
        }
        int weight = 256 - command->level;
        if(command->effect == 0x80) weight = command->mode == PM_RGB32 ? -2 : -1;
        else if(command->effect == 0) weight = 256;
        const Rect_t* dst = &command->dst;
        live->dst[i][0] = dst->l;
        live->dst[i][1] = dst->t;
        live->dst[i][2] = dst->r;
        live->dst[i][3] = dst->b;
        live->draw[i][0] = command->src.l;
        live->draw[i][1] = command->src.t;
        live->draw[i][2] = layer;
        live->draw[i][3] = weight;
    }
    return live->layers > 0;
}

static void PackRgba(uint8_t* out, const Bmp_t* bitmap)
{
    for(int y = 0; y < bitmap->h; ++y) {
        const uint8_t* row = bitmap->pixels + (size_t)y * bitmap->pitch;
        for(int x = 0; x < bitmap->w; ++x, row += 4, out += 4) {
            out[0] = row[2];
            out[1] = row[1];
            out[2] = row[0];
            out[3] = row[3];
        }
    }
}

static size_t CompareRgb(const uint8_t* rgba, const Bmp_t* cpu)
{
    size_t different = 0;
    for(int y = 0; y < cpu->h; ++y) {
        const uint8_t* row = cpu->pixels + (size_t)y * cpu->pitch;
        for(int x = 0; x < cpu->w; ++x, row += 4, rgba += 4)
            different += rgba[0] != row[2] || rgba[1] != row[1] || rgba[2] != row[0];
    }
    return different;
}

static int CompareLivePixels(const CompositorFrame_t* frame, const LiveFrame_t* live,
    const Bmp_t* cpu, uint8_t* buffer)
{
    GpuCanvas_t canvas;
    if(!CreateCanvas(&canvas, frame->width, frame->height, live->textureWidth, live->textureHeight, live->layers)) {
        OsAndroid_Log("GPU live FAIL: offline framebuffer setup failed");
        return 0;
    }
    size_t uploadBytes = 0;
    for(int i = 0; i < live->layers; ++i) {
        const Bmp_t* bitmap = &live->bitmaps[i];
        PackRgba(buffer, bitmap);
        glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, i, bitmap->w, bitmap->h, 1,
            GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, buffer);
        uploadBytes += (size_t)bitmap->w * bitmap->h * 4;
    }
    GLenum error = DrawAndRead(&canvas, frame->count, &live->dst[0][0], &live->draw[0][0],
        frame->width, frame->height, buffer);
    char log[224];
    if(error != GL_NO_ERROR) {
        snprintf(log, sizeof log, "GPU live FAIL: GL error 0x%x", error);
        OsAndroid_Log(log);
        return 0;
    }
    size_t changed = CompareRgb(buffer, cpu);
    ++gLiveChecked;
    if(changed) ++gLiveMismatched;
    snprintf(log, sizeof log,
        "GPU live %s: sample=%u canvas=%dx%d commands=%d different_pixels=%zu upload_bytes=%zu readback_bytes=%zu",
        changed ? "DIFF" : "PASS", gLiveChecked, frame->width, frame->height, frame->count,
        changed, uploadBytes, (size_t)frame->width * frame->height * 4);
    OsAndroid_Log(log);
    return gLiveChecked < LIVE_LIMIT;
}

static CompositorCompareResult_t ObserveLiveFrame(const CompositorFrame_t* frame, const Bmp_t* cpu)
{
    EGLContext previous = eglGetCurrentContext();
    EGLDisplay display = eglGetCurrentDisplay();
    EGLSurface draw = eglGetCurrentSurface(EGL_DRAW);
    EGLSurface read = eglGetCurrentSurface(EGL_READ);
    if(previous == EGL_NO_CONTEXT || display == EGL_NO_DISPLAY || draw == EGL_NO_SURFACE ||
        read == EGL_NO_SURFACE || eglQueryAPI() != EGL_OPENGL_ES_API) {
        if(++gLiveSkipped == 1)
            OsAndroid_Log("GPU live: waiting for the game window context");
        return COMPOSITOR_COMPARE_RETRY;
    }
    LiveFrame_t live = {0};
    if(!DescribeLiveFrame(frame, &live)) {
        ++gLiveSkipped;
        OsAndroid_Log("GPU live SKIP: a captured bitmap changed or was unavailable");
        return COMPOSITOR_COMPARE_CONTINUE;
    }
    uint64_t readback = (uint64_t)frame->width * frame->height * 4;
    uint64_t layerBytes = (uint64_t)live.textureWidth * live.textureHeight * 4;
    uint64_t bufferBytes = readback > layerBytes ? readback : layerBytes;
    if(bufferBytes > LIVE_BUFFER_BUDGET || layerBytes > LIVE_TEXTURE_BUDGET / (unsigned)live.layers) {
        ++gLiveSkipped;
        OsAndroid_Log("GPU live SKIP: offline allocation budget exceeded");
        return COMPOSITOR_COMPARE_CONTINUE;
    }
    uint8_t* buffer = malloc((size_t)bufferBytes);
    if(!buffer) {
        ++gLiveSkipped;
        OsAndroid_Log("GPU live SKIP: no staging buffer");
        return COMPOSITOR_COMPARE_STOP;
    }

    TestContext_t test = {EGL_NO_CONTEXT, EGL_NO_SURFACE};
    int status = OpenTestContext(display, &test);
    int keepSampling = 0;
    if(status == 0)
        keepSampling = CompareLivePixels(frame, &live, cpu, buffer);
    else {
        ++gLiveSkipped;
        OsAndroid_Log("GPU live SKIP: could not open the test GLES3 context");
    }
    free(buffer);

    /* The display belongs to the window renderer. Rebind its context before
     * destroying ours, and rebuild the renderer if the rebind failed. */
    if((eglGetCurrentContext() != previous || eglGetCurrentSurface(EGL_DRAW) != draw ||
        eglGetCurrentSurface(EGL_READ) != read) && !eglMakeCurrent(display, draw, read, previous)) {
        OsAndroid_Log("GPU live FAIL: window context could not be restored");
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        CloseTestContext(display, &test);
        OsAndroid_RenderClose();
        return COMPOSITOR_COMPARE_STOP;
    }
    CloseTestContext(display, &test);
    return keepSampling ? COMPOSITOR_COMPARE_CONTINUE : COMPOSITOR_COMPARE_STOP;
}

#ifndef GPU_COMPARE_CPU_TEST
static int WindowIsCurrent(ANativeWindow* window, unsigned generation)
{
    AndroidHost_t* host = gAndroidHost;
    pthread_mutex_lock(&host->lock);
    int current = host->resumed && !host->destroyed && host->window == window && host->redraw == generation;
    pthread_mutex_unlock(&host->lock);
    return current;
}

/* Keep a test image on screen briefly while respecting a pause or a new Surface. */
static int HoldTestImage(ANativeWindow* window, unsigned generation)
{
    for(int i = 0; i < 35; ++i) {
        if(!WindowIsCurrent(window, generation)) return 0;
        OS_SleepMs(20);
    }
    return WindowIsCurrent(window, generation);
}

static int OpenWindowTest(EGLDisplay display, ANativeWindow* window, TestContext_t* test)
{
    static const EGLint configAttrs[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    static const EGLint contextAttrs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLConfig config;
    EGLint configs = 0, format;
    if(!eglChooseConfig(display, configAttrs, &config, 1, &configs) || configs < 1 ||
        !eglGetConfigAttrib(display, config, EGL_NATIVE_VISUAL_ID, &format) ||
        ANativeWindow_setBuffersGeometry(window, 0, 0, format) != 0)
        return 0;
    test->context = eglCreateContext(display, config, EGL_NO_CONTEXT, contextAttrs);
    if(test->context == EGL_NO_CONTEXT)
        return 0;
    test->surface = eglCreateWindowSurface(display, config, window, NULL);
    return test->surface != EGL_NO_SURFACE &&
        eglMakeCurrent(display, test->surface, test->surface, test->context) && eglSwapInterval(display, 1);
}

static int PaintWindow(EGLDisplay display, EGLSurface surface, const GpuFrame_t* frame, int scale)
{
    EGLint w, h;
    if(!eglQuerySurface(display, surface, EGL_WIDTH, &w) || !eglQuerySurface(display, surface, EGL_HEIGHT, &h) ||
        w <= 0 || h <= 0) return 0;
    Viewport_t v = AndroidViewport(w, h, WIDTH, HEIGHT, scale);
    if(v.w <= 0 || v.h <= 0) return 0;
    GpuCanvas_t canvas;
    if(!CreateCanvas(&canvas, WIDTH, HEIGHT, TEX_WIDTH, TEX_HEIGHT, COUNT(textures)))
        return 0;
    uint8_t uploaded[COUNT(textures)] = {0};
    for(int k = 0; k < frame->count; ++k) {
        int layer = frame->draw[k][2];
        if(uploaded[layer]) continue;
        const GpuTexture_t* tex = &textures[layer];
        glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, layer, tex->width, tex->height, 1,
            GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, tex->rgba);
        uploaded[layer] = 1;
    }
    DrawCommands(&canvas, frame->count, &frame->dst[0][0], &frame->draw[0][0]);
    if(glGetError() != GL_NO_ERROR)
        return 0;

    GLuint program = Program(presentShader);
    if(!program) return 0;
    glUseProgram(program);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    int bottom = h - v.y - v.h;
    glViewport(v.x, bottom, v.w, v.h);
    glBindTexture(GL_TEXTURE_2D, canvas.texture);
    glUniform1i(glGetUniformLocation(program, "composed"), 0);
    glUniform4f(glGetUniformLocation(program, "viewport"), v.x, bottom, v.w, v.h);
    glUniform1i(glGetUniformLocation(program, "linearFilter"), !AndroidViewportNearest(v, WIDTH, HEIGHT));
    glDrawArrays(GL_TRIANGLES, 0, 3);
    return glGetError() == GL_NO_ERROR;
}

static ANativeWindow* AcquireStableTestWindow(AndroidHost_t* host, unsigned* generation)
{
    /* Android can deliver a second surfaceChanged while entering landscape. */
    for(int elapsed = 0; elapsed < 3000;) {
        pthread_mutex_lock(&host->lock);
        int destroyed = host->destroyed;
        ANativeWindow* window = !destroyed && host->resumed ? host->window : NULL;
        *generation = host->redraw;
        if(window) ANativeWindow_acquire(window);
        pthread_mutex_unlock(&host->lock);
        if(destroyed) break;
        int delay = window ? 120 : 20;
        OS_SleepMs(delay);
        elapsed += delay;
        if(window) {
            if(WindowIsCurrent(window, *generation)) return window;
            ANativeWindow_release(window);
        }
    }
    return NULL;
}

static int PaintWindowSequence(EGLDisplay display, EGLSurface surface, ANativeWindow* window,
    unsigned generation, int scale, const GpuFrame_t* discarded, const char** stage)
{
    *stage = "first frame preparation";
    if(!WindowIsCurrent(window, generation) || !PaintWindow(display, surface, &frames[0], scale))
        return 0;
    *stage = "first frame swap";
    if(!WindowIsCurrent(window, generation) || !eglSwapBuffers(display, surface))
        return 0;
    OsAndroid_Log("GPU window: direct frame swapped, readback_bytes=0");

    *stage = "second frame preparation";
    if(!HoldTestImage(window, generation) || !PaintWindow(display, surface, discarded, scale) ||
        !WindowIsCurrent(window, generation))
        return 0;
    OsAndroid_Log("GPU window: injected pre-swap failure, GPU frame discarded");
    return 1;
}

/* An isolated test window, before the game starts. Show a GPU frame, discard
 * the next prepared back buffer, then present its CPU reference via GLES2. */
static int TryWindowPresentation(ANativeWindow* window, unsigned generation, int scale)
{
    const GpuFrame_t* discarded = &frames[COUNT(frames) - 1];
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    TestContext_t test = {EGL_NO_CONTEXT, EGL_NO_SURFACE};
    int opened = display != EGL_NO_DISPLAY && eglInitialize(display, NULL, NULL);
    int injected = 0;
    const char* stage = "EGL display";
    if(opened) {
        stage = "GLES3 window setup";
        if(eglBindAPI(EGL_OPENGL_ES_API) && OpenWindowTest(display, window, &test))
            injected = PaintWindowSequence(display, test.surface, window, generation, scale, discarded, &stage);
    }
    if(!injected && WindowIsCurrent(window, generation)) {
        char log[128];
        snprintf(log, sizeof log, "GPU window: %s failed, EGL error 0x%x", stage, (unsigned)eglGetError());
        OsAndroid_Log(log);
    }
    if(opened) {
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        CloseTestContext(display, &test);
        eglTerminate(display);
        eglReleaseThread();
    }

    if(!WindowIsCurrent(window, generation)) return 77;
    uint32_t pixels[WIDTH * HEIGHT];
    memcpy(pixels, discarded->reference, sizeof pixels);
    AndroidDamage_t damage = {.r = WIDTH, .b = HEIGHT};
    int restored = OsAndroid_RenderDamage(window, generation, pixels, WIDTH, HEIGHT, &damage, scale, NULL) > 0;
    int current = WindowIsCurrent(window, generation);
    if(restored) {
        OsAndroid_Log("GPU window: CPU reference swapped");
        if(current) HoldTestImage(window, generation);
    }
    OsAndroid_RenderClose();
    return current ? !(injected && restored) : 77;
}

static int TestWindowPresentation(void)
{
    AndroidHost_t* host = gAndroidHost;
    for(int attempt = 0; attempt < 3; ++attempt) {
        unsigned generation;
        ANativeWindow* window = AcquireStableTestWindow(host, &generation);
        if(!window) break;
        int result = TryWindowPresentation(window, generation, host->scaleMode);
        ANativeWindow_release(window);
        if(result != 77) {
            OsAndroid_Log(result ? "GPU window FAILED" : "GPU window ALL PASSED");
            return result;
        }
        OsAndroid_Log("GPU window: Surface changed, restarting the sequence");
    }
    OsAndroid_Log("GPU window SKIP: no stable Surface");
    return 77;
}
#endif

static int Enabled(const char* property)
{
    char value[PROP_VALUE_MAX];
    return __system_property_get(property, value) == 1 && value[0] == '1';
}

int __wrap_Engine_Main(const char* options)
{
#ifndef GPU_COMPARE_CPU_TEST
    if(Enabled("debug.openbgi.gpu_window_test"))
        return TestWindowPresentation();
#endif
    if(!Enabled("debug.openbgi.gpu_compare")) {
        if(!Enabled("debug.openbgi.gpu_live_compare"))
            return __real_Engine_Main(options);
        char log[160];
        gLiveChecked = gLiveMismatched = gLiveSkipped = 0;
        OsAndroid_Log("GPU live: sampling eligible game frames");
        Compositor_SetCompareObserver(ObserveLiveFrame);
        int code = __real_Engine_Main(options);
        Compositor_SetCompareObserver(NULL);
        snprintf(log, sizeof log, "GPU live summary: checked=%u mismatched=%u skipped=%u",
            gLiveChecked, gLiveMismatched, gLiveSkipped);
        OsAndroid_Log(log);
        return code;
    }
    OsAndroid_Log("GPU compare: first GLES3 context");
    int code = RunOnce();
    if(code == 0) {
        OsAndroid_Log("GPU compare: rebuilt GLES3 context");
        code = RunOnce();
        if(code == 77) code = 1;
    }
    OsAndroid_Log(code == 0 ? "GPU compare ALL PASSED" :
        code == 77 ? "GPU compare SKIPPED" : "GPU compare FAILED");
    return code;
}
