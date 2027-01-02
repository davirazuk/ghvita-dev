// OpenGL 3.3's core profile under the PC's drawing code (gl_core.c): the console's driver (a PS5's, tools/ps5) has that and nothing older, and the game draws as OpenGL 1.1 and 2.1
// had it - matrices, arrays in its own memory, an alpha test, a screen with its own anti-aliasing. Those calls come here instead; the rest go straight on. Built in with -DGHV_CORE=ON, on a PC
// too: the same pictures as the PC's own way of drawing is how it's proven (tools/ps5/same.sh)
#pragma once
#ifdef GHV_ES3
// a phone's OpenGL ES 3: the same drawing, with the old names it never had (only ever said to what's below)
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#define GLSL_HEAD "#version 300 es\nprecision highp float; precision highp int; precision highp sampler2D; precision highp sampler2DArray;\n"
#define glClearDepth(d) glClearDepthf((GLfloat)(d))
#define glDepthRange(a, b) glDepthRangef((GLfloat)(a), (GLfloat)(b))
enum { GL_ALPHA_TEST = 0x0BC0, GL_MODELVIEW = 0x1700, GL_PROJECTION = 0x1701, GL_VERTEX_ARRAY = 0x8074, GL_COLOR_ARRAY = 0x8076, GL_TEXTURE_COORD_ARRAY = 0x8078, GL_TEXTURE_ENV = 0x2300,
       GL_TEXTURE_ENV_MODE = 0x2200, GL_TEXTURE_ENV_COLOR = 0x2201, GL_MODULATE = 0x2100, GL_COMBINE = 0x8570, GL_COMBINE_RGB = 0x8571, GL_COMBINE_ALPHA = 0x8572, GL_SOURCE0_RGB = 0x8580,
       GL_SOURCE1_RGB = 0x8581, GL_SOURCE2_RGB = 0x8582, GL_SOURCE0_ALPHA = 0x8588, GL_SOURCE1_ALPHA = 0x8589, GL_OPERAND0_RGB = 0x8590, GL_OPERAND1_RGB = 0x8591, GL_OPERAND0_ALPHA = 0x8598,
       GL_OPERAND1_ALPHA = 0x8599, GL_PREVIOUS = 0x8578, GL_PRIMARY_COLOR = 0x8577, GL_CONSTANT = 0x8576, GL_INTERPOLATE = 0x8575, GL_MULTISAMPLE = 0x809D };
#else
#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES 1
#endif
#include <GL/gl.h>
#include <GL/glext.h>
#define GLSL_HEAD "#version 330 core\n"
#endif
#include <stdbool.h>
#include <stddef.h>

// after the context's made, before anything's drawn. samples: the screen's anti-aliasing (0 none; what the card hasn't got comes out as fewer). False: this card can't
bool gc_init(int w, int h, int samples);
void gc_size(int w, int h);             // the window's another size (between frames)
// what's drawn goes on a screen of our own. gc_show: put on the window (part: of its width and height, what's been drawn into; the rest of it stretched away), which can be read then; gc_shown: it's been
// swapped, a new frame begins
void gc_show(int w, int h, float part);
void gc_shown(void);
void gc_meter(char * out, size_t size);    // where the driver's time went since it was last asked
void * gc_proc(const char * name);      // one of ours by its OpenGL name, NULL: the driver's own
const float * gc_mvp(void);             // the two matrices as they are now, one after the other
typedef struct { float p[3], uv[2]; uint32_t col, which; } SoupCorner;         // (which: of `tex`; for gc_quads, + 128: added on)
// four-cornered pieces out of one array, n of them, with up to gc_quads_most() pictures between them. mixed: some are laid over what's there and some added on, and the card's blending is set for both at once
// (GL_ONE, GL_ONE_MINUS_SRC_ALPHA)
void gc_quads(const SoupCorner * corners, int n, const GLuint * tex, int ntex, bool mixed);
int gc_quads_most(void);
void gc_shader_said(unsigned kind, int n, const char * const * parts);      // tests: GHV_SHADERDUMP=folder, every shader as it's given to the driver

void gcEnable(GLenum what);
void gcDisable(GLenum what);
void gcEnableClientState(GLenum what);
void gcDisableClientState(GLenum what);
void gcAlphaFunc(GLenum how, float ref);
void gcColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a);
void gcDepthMask(GLboolean on);
void gcDepthFunc(GLenum how);
void gcClearColor(float r, float g, float b, float a);
void gcClear(GLbitfield what);
void gcColor4f(float r, float g, float b, float a);
void gcMatrixMode(GLenum which);
void gcLoadIdentity(void);
void gcLoadMatrixf(const float * m);
void gcOrtho(double l, double r, double b, double t, double n, double f);
void gcTranslatef(float x, float y, float z);
void gcScalef(float x, float y, float z);
void gcTexEnvi(GLenum a, GLenum b, GLint c);
void gcTexEnvfv(GLenum a, GLenum b, const float * c);
void gcVertexPointer(GLint size, GLenum type, GLsizei stride, const void * p);
void gcTexCoordPointer(GLint size, GLenum type, GLsizei stride, const void * p);
void gcColorPointer(GLint size, GLenum type, GLsizei stride, const void * p);
void gcDrawElements(GLenum mode, GLsizei n, GLenum type, const void * idx);
int gc_many_most(void);         // how many pictures one draw may have (0: one)
bool gc_many(GLuint which, const GLuint * tex, int from, int ntex, GLsizei n, uintptr_t idx);
bool gc_soup_ok(void);          // (this card does what follows as it should)
bool gc_soup(const SoupCorner * c, int nv, const uint16_t * idx, int n, const GLuint * tex, int ntex);
void gcBindTexture(GLenum target, GLuint t);
void gcActiveTexture(GLenum unit);
void gcDeleteTextures(GLsizei n, const GLuint * t);
void gcTexImage2D(GLenum target, GLint level, GLint kept, GLsizei w, GLsizei h, GLint border, GLenum format, GLenum type, const void * px);
void gcCopyTexSubImage2D(GLenum target, GLint level, GLint xo, GLint yo, GLint x, GLint y, GLsizei w, GLsizei h);
void gcReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, void * px);
const GLubyte * gcGetString(GLenum what);
// (what gfx.c and crowd3d.c ask the driver for by name)
void gcBindBuffer(GLenum target, GLuint b);
void gcBufferData(GLenum target, GLsizeiptr size, const void * data, GLenum use);
void gcBufferSubData(GLenum target, GLintptr at, GLsizeiptr size, const void * data);
void gcDeleteBuffers(GLsizei n, const GLuint * b);
void gcUseProgram(GLuint p);
void gcBindVertexArray(GLuint v);
void gcBindFramebuffer(GLenum target, GLuint fb);
void gcDeleteFramebuffers(GLsizei n, const GLuint * fb);

#ifndef GL_CORE_ITSELF
#define glEnable gcEnable
#define glDisable gcDisable
#define glEnableClientState gcEnableClientState
#define glDisableClientState gcDisableClientState
#define glAlphaFunc gcAlphaFunc
#define glColorMask gcColorMask
#define glDepthMask gcDepthMask
#define glDepthFunc gcDepthFunc
#define glClearColor gcClearColor
#define glClear gcClear
#define glColor4f gcColor4f
#define glMatrixMode gcMatrixMode
#define glLoadIdentity gcLoadIdentity
#define glLoadMatrixf gcLoadMatrixf
#define glOrtho gcOrtho
#define glTranslatef gcTranslatef
#define glScalef gcScalef
#define glTexEnvi gcTexEnvi
#define glTexEnvfv gcTexEnvfv
#define glVertexPointer gcVertexPointer
#define glTexCoordPointer gcTexCoordPointer
#define glColorPointer gcColorPointer
#define glDrawElements gcDrawElements
#define glBindTexture gcBindTexture
#define glActiveTexture gcActiveTexture
#define glDeleteTextures gcDeleteTextures
#define glTexImage2D gcTexImage2D
#define glCopyTexSubImage2D gcCopyTexSubImage2D
#define glReadPixels gcReadPixels
#define glGetString gcGetString
#endif
