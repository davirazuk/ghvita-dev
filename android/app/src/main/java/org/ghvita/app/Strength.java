package org.ghvita.app;

import android.app.ActivityManager;
import android.content.Context;
import android.opengl.EGL14;
import android.opengl.EGLConfig;
import android.opengl.EGLContext;
import android.opengl.EGLDisplay;
import android.opengl.EGLSurface;
import android.opengl.GLES30;
import android.util.Log;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.IntBuffer;

// Which of the two games in the app this phone starts: libmain3 draws what a PC does (OpenGL ES 3), libmain as phones always had it, for the ones that can do no more. files/draws.txt says it:
// "3 ..." or "1 ...", and why. Nobody has to choose: the first start times the phone's graphics for a fifth of a second, and a song that couldn't be held at 60 a second with everything that can be let
// go of let go of says "1" for the next start (src/plat_sdl.c, plat_too_much)
final class Strength {
    private static final String TAG = "GHVita";
    // billions of dots a second, two pictures read for each and laid over what's there. The whole stage at its smallest wants about one
    private static final float ENOUGH = 2.0f;

    static boolean full(Context at) {
        File here = at.getFilesDir(), says = new File(here, "draws.txt"), going = new File(here, "starting3.txt");
        try {
            if (!new File(at.getApplicationInfo().nativeLibraryDir, "libmain3.so").exists())
                return false;           // (a 32 bit phone)
            if (going.exists()) {       // (the last time it never got its first pictures up: src/plat_sdl.c takes this away after three seconds of them)
                going.delete();
                write(says, "1 it never got going");
            }
            String s = read(says);
            if (s.isEmpty())
                write(says, s = look(at));
            Log.i(TAG, "draws: " + s);
            if (!s.startsWith("3"))
                return false;
            write(going, "3");
            return true;
        } catch (Throwable e) {
            Log.w(TAG, "which of the two to start", e);
            return false;
        }
    }

    private static String look(Context at) {
        ActivityManager am = (ActivityManager) at.getSystemService(Context.ACTIVITY_SERVICE);
        ActivityManager.MemoryInfo m = new ActivityManager.MemoryInfo();
        am.getMemoryInfo(m);
        int gl = am.getDeviceConfigurationInfo().reqGlEsVersion;
        if (gl < 0x30000)
            return "1 OpenGL ES " + (gl >> 16) + "." + (gl & 0xffff);
        if (m.totalMem < 3400L << 20)
            return "1 " + (m.totalMem >> 20) + " MB of memory";
        float f = fill();
        return (f >= ENOUGH && known(card) ? "3 " : "1 ") + String.format(java.util.Locale.US, "%.1f billion dots a second, ", f) + card;
    }

    // The makes of graphics it's been run on, or that are the same inside: Qualcomm's Adreno from the 600s on, ARM's Mali-G and Immortalis, Samsung's Xclipse. Any other keeps the plain game, unless it's
    // asked for in Options
    private static String card = "";

    private static boolean known(String c) {
        if (c.contains("Immortalis") || c.contains("Xclipse"))
            return true;
        java.util.regex.Matcher a = java.util.regex.Pattern.compile("Adreno\\D*(\\d{3})").matcher(c), g = java.util.regex.Pattern.compile("Mali-G(\\d{2,3})").matcher(c);
        return a.find() ? Integer.parseInt(a.group(1)) >= 600 : g.find() && Integer.parseInt(g.group(1)) >= 57;
    }

    private static int shader(int kind, String text) {
        int s = GLES30.glCreateShader(kind);
        GLES30.glShaderSource(s, text);
        GLES30.glCompileShader(s);
        return s;
    }

    private static float fill() {
        EGLDisplay d = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY);
        int[] v = new int[2], n = new int[1];
        if (!EGL14.eglInitialize(d, v, 0, v, 1))
            return 0;
        EGLConfig[] c = new EGLConfig[1];
        int[] want = {EGL14.EGL_RENDERABLE_TYPE, 0x40, EGL14.EGL_SURFACE_TYPE, EGL14.EGL_PBUFFER_BIT, EGL14.EGL_RED_SIZE, 8, EGL14.EGL_GREEN_SIZE, 8, EGL14.EGL_BLUE_SIZE, 8, EGL14.EGL_NONE};
        if (!EGL14.eglChooseConfig(d, want, 0, c, 0, 1, n, 0) || n[0] < 1)
            return 0;
        EGLContext x = EGL14.eglCreateContext(d, c[0], EGL14.EGL_NO_CONTEXT, new int[] {EGL14.EGL_CONTEXT_CLIENT_VERSION, 3, EGL14.EGL_NONE}, 0);
        EGLSurface s = EGL14.eglCreatePbufferSurface(d, c[0], new int[] {EGL14.EGL_WIDTH, 16, EGL14.EGL_HEIGHT, 16, EGL14.EGL_NONE}, 0);
        float got = 0;
        if (EGL14.eglMakeCurrent(d, s, s, x)) {
            card = "" + GLES30.glGetString(GLES30.GL_RENDERER);
            final int w = 1280, h = 720, side = 512;
            int[] tex = new int[2], fb = new int[1];
            GLES30.glGenTextures(2, tex, 0);
            IntBuffer px = ByteBuffer.allocateDirect(side * side * 4).order(ByteOrder.nativeOrder()).asIntBuffer();
            int r = 12345;
            for (int i = 0; i < side * side; i++)
                px.put(i, r = r * 1103515245 + 12345);
            for (int i = 0; i < 2; i++) {
                GLES30.glBindTexture(GLES30.GL_TEXTURE_2D, tex[i]);
                GLES30.glTexImage2D(GLES30.GL_TEXTURE_2D, 0, GLES30.GL_RGBA8, i == 0 ? side : w, i == 0 ? side : h, 0, GLES30.GL_RGBA, GLES30.GL_UNSIGNED_BYTE, i == 0 ? px : null);
                GLES30.glTexParameteri(GLES30.GL_TEXTURE_2D, GLES30.GL_TEXTURE_MIN_FILTER, GLES30.GL_LINEAR);
            }
            GLES30.glGenFramebuffers(1, fb, 0);
            GLES30.glBindFramebuffer(GLES30.GL_FRAMEBUFFER, fb[0]);
            GLES30.glFramebufferTexture2D(GLES30.GL_FRAMEBUFFER, GLES30.GL_COLOR_ATTACHMENT0, GLES30.GL_TEXTURE_2D, tex[1], 0);
            int p = GLES30.glCreateProgram();
            GLES30.glAttachShader(p, shader(GLES30.GL_VERTEX_SHADER, "#version 300 es\nout vec2 u;\nvoid main() { u = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)); gl_Position = vec4(u * 2.0 - 1.0, 0.0, 1.0); }\n"));
            GLES30.glAttachShader(p, shader(GLES30.GL_FRAGMENT_SHADER, "#version 300 es\nprecision highp float; uniform sampler2D s; uniform float k; in vec2 u; out vec4 o;\n"
                + "void main() { vec4 a = texture(s, u * 1.7 + k), b = texture(s, u.yx * 2.3 - k); o = vec4(a.rgb * b.rgb + k * 0.01, a.a * 0.5); }\n"));
            GLES30.glLinkProgram(p);
            GLES30.glGetProgramiv(p, GLES30.GL_LINK_STATUS, n, 0);
            if (n[0] != 0 && GLES30.glCheckFramebufferStatus(GLES30.GL_FRAMEBUFFER) == GLES30.GL_FRAMEBUFFER_COMPLETE) {
                GLES30.glUseProgram(p);
                GLES30.glBindTexture(GLES30.GL_TEXTURE_2D, tex[0]);
                int k = GLES30.glGetUniformLocation(p, "k");
                GLES30.glEnable(GLES30.GL_BLEND);
                GLES30.glBlendFunc(GLES30.GL_SRC_ALPHA, GLES30.GL_ONE_MINUS_SRC_ALPHA);
                GLES30.glViewport(0, 0, w, h);
                ByteBuffer one = ByteBuffer.allocateDirect(4);
                // (it's slow till it has woken up: rounds of it for a fifth of a second, and the best of them)
                long from = System.nanoTime(), now = from;
                while (now - from < 220000000L) {
                    long t = System.nanoTime();
                    for (int i = 0; i < 24; i++) {
                        GLES30.glUniform1f(k, i * 0.037f);
                        GLES30.glDrawArrays(GLES30.GL_TRIANGLES, 0, 3);
                    }
                    GLES30.glReadPixels(0, 0, 1, 1, GLES30.GL_RGBA, GLES30.GL_UNSIGNED_BYTE, one);      // (till it's done)
                    now = System.nanoTime();
                    got = Math.max(got, 24f * w * h / (now - t));
                }
            }
            EGL14.eglMakeCurrent(d, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT);
        }
        EGL14.eglDestroySurface(d, s);
        EGL14.eglDestroyContext(d, x);
        return got;
    }

    private static String read(File f) {
        try (FileInputStream in = new FileInputStream(f)) {
            byte[] b = new byte[200];
            int n = in.read(b);
            return n > 0 ? new String(b, 0, n, "UTF-8").trim() : "";
        } catch (Exception e) {
            return "";
        }
    }

    private static void write(File f, String s) {
        try (FileOutputStream out = new FileOutputStream(f)) {
            out.write((s + "\n").getBytes("UTF-8"));
        } catch (Exception e) {
            Log.w(TAG, "couldn't write " + f, e);
        }
    }
}
