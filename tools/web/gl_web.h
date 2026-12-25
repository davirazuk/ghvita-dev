// The browser's graphics: the OpenGL 1.1 calls the game makes (src/gfx.c), straight onto WebGL (gl_web.c).
// Emscripten's own stand-in for them (LEGACY_GL_EMULATION) is JavaScript that works every draw out afresh, and it mixed up what's in the graphics card's
// memory with what isn't, so the game had to send every venue, instrument and rocker again for every frame. Here they stay on the card, as on every
// other device, and a draw is four or five calls.
#pragma once
#include <GLES2/gl2.h>
#include <stdbool.h>
#include <stddef.h>

typedef double GLdouble;
#define GL_CLIENT_VERTEX_ARRAY_BIT 2
#define GL_MODULATE 0x2100
#define GL_TEXTURE_ENV 0x2300
#define GL_TEXTURE_ENV_MODE 0x2200
#define GL_MODELVIEW 0x1700
#define GL_PROJECTION 0x1701
#define GL_VERTEX_ARRAY 0x8074
#define GL_COLOR_ARRAY 0x8076
#define GL_TEXTURE_COORD_ARRAY 0x8078
#define GL_ALPHA_TEST 0x0BC0

// (after the window's made, before anything's drawn; false: this browser can't)
bool wg_init(void);
void wg_frame(void);                    // a new frame's begun: last frame's corners may be written over
int wg_version(void);                   // 1 or 2, WebGL's
bool wg_has(const char * extension);

// four-cornered pieces out of one array (24 bytes a corner: x y z, u v, colour), n of them
void wg_quads(const void * corners, int n);
void wg_shape(bool on);                 // the corners' colour whatever the picture's, its clear parts clear
// pictures drawn into, where they can be (0: not here)
unsigned wg_target(unsigned tex, int w, int h);
void wg_target_free(unsigned fbo);
void wg_target_on(unsigned fbo);

void wgEnable(GLenum what);
void wgDisable(GLenum what);
void wgEnableClientState(GLenum what);
void wgDisableClientState(GLenum what);
void wgAlphaFunc(GLenum how, float ref);
void wgBlendFunc(GLenum src, GLenum dst);
void wgDepthMask(GLboolean on);
void wgDepthFunc(GLenum how);
void wgCullFace(GLenum which);
void wgFrontFace(GLenum which);
void wgColor4f(float r, float g, float b, float a);
void wgMatrixMode(GLenum which);
void wgLoadIdentity(void);
void wgLoadMatrixf(const float * m);
void wgOrtho(double l, double r, double b, double t, double n, double f);
void wgTranslatef(float x, float y, float z);
void wgScalef(float x, float y, float z);
void wgBindTexture(GLenum target, GLuint t);
void wgDeleteTextures(GLsizei n, const GLuint * t);
void wgBindBuffer(GLenum target, GLuint b);
void wgBufferData(GLenum target, ptrdiff_t size, const void * data, GLenum use);
void wgBufferSubData(GLenum target, ptrdiff_t at, ptrdiff_t size, const void * data);
void wgDeleteBuffers(GLsizei n, const GLuint * b);
void wgVertexPointer(GLint size, GLenum type, GLsizei stride, const void * p);
void wgTexCoordPointer(GLint size, GLenum type, GLsizei stride, const void * p);
void wgColorPointer(GLint size, GLenum type, GLsizei stride, const void * p);
void wgDrawElements(GLenum mode, GLsizei n, GLenum type, const void * idx);
void wgViewport(GLint x, GLint y, GLsizei w, GLsizei h);
void wgTexEnvi(GLenum a, GLenum b, GLint c);
GLenum wgGetError(void);

#ifndef GL_WEB_ITSELF
#define glEnable wgEnable
#define glDisable wgDisable
#define glEnableClientState wgEnableClientState
#define glDisableClientState wgDisableClientState
#define glAlphaFunc wgAlphaFunc
#define glBlendFunc wgBlendFunc
#define glDepthMask wgDepthMask
#define glDepthFunc wgDepthFunc
#define glCullFace wgCullFace
#define glFrontFace wgFrontFace
#define glColor4f wgColor4f
#define glMatrixMode wgMatrixMode
#define glLoadIdentity wgLoadIdentity
#define glLoadMatrixf wgLoadMatrixf
#define glOrtho wgOrtho
#define glTranslatef wgTranslatef
#define glScalef wgScalef
#define glBindTexture wgBindTexture
#define glDeleteTextures wgDeleteTextures
#define glBindBuffer wgBindBuffer
#define glBufferData wgBufferData
#define glBufferSubData wgBufferSubData
#define glDeleteBuffers wgDeleteBuffers
#define glVertexPointer wgVertexPointer
#define glTexCoordPointer wgTexCoordPointer
#define glColorPointer wgColorPointer
#define glDrawElements wgDrawElements
#define glViewport wgViewport
#define glTexEnvi wgTexEnvi
#define glGetError wgGetError
#endif
