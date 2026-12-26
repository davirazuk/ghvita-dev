/* SDL2's window and OpenGL context on a PS5: the whole screen, drawn by the console's own graphics chip through the PS5 OpenGL SDK's EGL.
 * After that SDK's own integration/SDL2/SDL_ps5g19.c (Copyright (C) 2026 BlackBearReloaded, github.com/BlackBearRevived/ps5-opengl), with the picture's size and rate chosen as the program starts instead
 * of when it's built: the environment's GHV_PS5_MODE, "2560x1440@60" (1920x1080, 2560x1440 or 3840x2160; 60 or 120).
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "SDL_internal.h"
#include "video/SDL_sysvideo.h"
#include "events/SDL_keyboard_c.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <ps5_opengl_display_modes.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct {
    EGLDisplay display;
    EGLConfig config;
    EGLSurface surface;
    EGLContext context;
    SDL_Window * window;
    int w, h, hz, interval;
} Ps5;

static int egl_error(const char * what)
{
    return SDL_SetError("ps5: %s: EGL error 0x%04x", what, (unsigned)eglGetError());
}

static int video_init(_THIS)
{
    Ps5 * g = _this->driverdata;
    const char * want = getenv("GHV_PS5_MODE");
    g->w = 1920, g->h = 1080, g->hz = 60;
    if (want)
        sscanf(want, "%dx%d@%d", &g->w, &g->h, &g->hz);
    g->display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (g->display == EGL_NO_DISPLAY)
        return egl_error("eglGetDisplay");
    /* (only before it's begun; a size it hasn't got: the one every television has) */
    if (!eglSetDisplayModePS5(g->display, g->w, g->h))
        eglGetError(), g->w = 1920, g->h = 1080, eglSetDisplayModePS5(g->display, g->w, g->h);
    if (!eglSetDisplayRefreshPS5(g->display, g->hz))
        eglGetError(), g->hz = 60, eglSetDisplayRefreshPS5(g->display, g->hz);
    if (!eglInitialize(g->display, NULL, NULL)) {
        g->display = EGL_NO_DISPLAY;
        return egl_error("eglInitialize");
    }
    SDL_DisplayMode mode;
    SDL_zero(mode);
    mode.format = SDL_PIXELFORMAT_ABGR8888, mode.w = g->w, mode.h = g->h, mode.refresh_rate = g->hz;
    const int i = SDL_AddBasicVideoDisplay(&mode);
    return i < 0 ? -1 : SDL_AddDisplayMode(&_this->displays[i], &mode) ? 0 : -1;
}

static int load_library(_THIS, const char * path)
{
    (void)_this;
    return path ? SDL_SetError("ps5: OpenGL is part of the program") : 0;
}

static void * get_proc(_THIS, const char * name)
{
    (void)_this;
    return name && *name ? (void *)eglGetProcAddress(name) : NULL;
}

static int create_window(_THIS, SDL_Window * window)
{
    Ps5 * g = _this->driverdata;
    const EGLint like[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
    EGLint n = 0;
    if (g->window || g->surface)
        return SDL_SetError("ps5: one window");
    if (!eglChooseConfig(g->display, like, &g->config, 1, &n) || n < 1)
        return egl_error("eglChooseConfig");
    g->surface = eglCreateWindowSurface(g->display, g->config, (EGLNativeWindowType)0, NULL);
    if (!g->surface)
        return egl_error("eglCreateWindowSurface");
    /* (whatever was asked for, it's the screen's size) */
    window->x = window->y = 0;
    window->w = window->windowed.w = g->w, window->h = window->windowed.h = g->h;
    window->flags = (window->flags | SDL_WINDOW_SHOWN | SDL_WINDOW_INPUT_FOCUS) & ~(Uint32)(SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE);
    g->window = window;
    g->interval = 1;
    SDL_SetKeyboardFocus(window);       /* (SDL listens to its pads for the window that has it) */
    return 0;
}

static int make_current(_THIS, SDL_Window * window, SDL_GLContext context)
{
    Ps5 * g = _this->driverdata;
    const EGLSurface s = context ? g->surface : EGL_NO_SURFACE;
    (void)window;
    return eglMakeCurrent(g->display, s, s, (EGLContext)context) ? 0 : egl_error("eglMakeCurrent");
}

static void delete_context(_THIS, SDL_GLContext context)
{
    Ps5 * g = _this->driverdata;
    if (context && context == g->context && eglDestroyContext(g->display, g->context))
        g->context = EGL_NO_CONTEXT;
}

static SDL_GLContext create_context(_THIS, SDL_Window * window)
{
    Ps5 * g = _this->driverdata;
    const int core = _this->gl_config.profile_mask == SDL_GL_CONTEXT_PROFILE_CORE;
    const EGLint like[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, _this->gl_config.major_version, EGL_CONTEXT_MINOR_VERSION_KHR, _this->gl_config.minor_version, EGL_CONTEXT_OPENGL_PROFILE_MASK_KHR,
                           core ? EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT_KHR : EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT_KHR, EGL_NONE};
    if (g->context || !eglBindAPI(EGL_OPENGL_API)) {
        egl_error("eglBindAPI");
        return NULL;
    }
    g->context = eglCreateContext(g->display, g->config, EGL_NO_CONTEXT, like);
    if (!g->context) {
        egl_error("eglCreateContext");
        return NULL;
    }
    if (make_current(_this, window, g->context) < 0) {
        delete_context(_this, g->context);
        return NULL;
    }
    return (SDL_GLContext)g->context;
}

static int set_interval(_THIS, int interval)
{
    Ps5 * g = _this->driverdata;
    interval = interval != 0;
    if (!eglSwapInterval(g->display, interval))
        return egl_error("eglSwapInterval");
    g->interval = interval;
    return 0;
}

static int get_interval(_THIS) { return ((Ps5 *)_this->driverdata)->interval; }

static int swap_window(_THIS, SDL_Window * window)
{
    Ps5 * g = _this->driverdata;
    (void)window;
    return eglSwapBuffers(g->display, g->surface) ? 0 : egl_error("eglSwapBuffers");
}

static void destroy_window(_THIS, SDL_Window * window)
{
    Ps5 * g = _this->driverdata;
    if (g->window != window)
        return;
    g->window = NULL;
    if (make_current(_this, NULL, NULL) == 0 && eglDestroySurface(g->display, g->surface))
        g->surface = EGL_NO_SURFACE;
}

static void set_window_size(_THIS, SDL_Window * window)
{
    Ps5 * g = _this->driverdata;
    window->w = window->windowed.w = g->w, window->h = window->windowed.h = g->h;
}

static void video_quit(_THIS)
{
    Ps5 * g = _this->driverdata;
    if (!g->display)
        return;
    delete_context(_this, g->context);
    if (!g->context && g->surface && eglDestroySurface(g->display, g->surface))
        g->surface = EGL_NO_SURFACE;
    if (!g->context && !g->surface)
        eglTerminate(g->display), g->display = EGL_NO_DISPLAY;
}

static void free_device(_THIS)
{
    SDL_free(_this->driverdata);
    SDL_free(_this);
}

static void pump_events(_THIS) { (void)_this; }

static SDL_VideoDevice * create_device(void)
{
    SDL_VideoDevice * d = SDL_calloc(1, sizeof(*d));
    if (!d || !(d->driverdata = SDL_calloc(1, sizeof(Ps5)))) {
        SDL_free(d);
        SDL_OutOfMemory();
        return NULL;
    }
    d->VideoInit = video_init, d->VideoQuit = video_quit, d->PumpEvents = pump_events;
    d->CreateSDLWindow = create_window, d->DestroyWindow = destroy_window, d->SetWindowSize = set_window_size;
    d->GL_LoadLibrary = load_library, d->GL_GetProcAddress = get_proc, d->GL_CreateContext = create_context, d->GL_MakeCurrent = make_current;
    d->GL_DeleteContext = delete_context, d->GL_SetSwapInterval = set_interval, d->GL_GetSwapInterval = get_interval, d->GL_SwapWindow = swap_window;
    d->free = free_device;
    return d;
}

VideoBootStrap PS5_bootstrap = {"ps5gl", "PS5 (EGL)", create_device, NULL};
