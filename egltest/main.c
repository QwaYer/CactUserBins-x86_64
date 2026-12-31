/* egltest — a minimal EGL/GLES2 bring-up check for CactOS.
 *
 * Creates an EGL display, an OpenGL ES 2 context and a pbuffer surface, clears
 * to a known colour and reads the pixel back.  The tool links libEGL and
 * libGLESv2 (Mesa), so whichever gallium driver Mesa picks for the display is
 * what actually runs: iris on a real Intel GPU (a /dev/dri render node is
 * present) and llvmpipe otherwise.  On a CactOS boot with the i915 module
 * loaded the renderer string should say "Mesa Intel(R) UHD Graphics 630 ...",
 * without it "llvmpipe (LLVM ...)".
 *
 * Exit status is 0 only when the read-back pixel matches the cleared colour, so
 * the tool doubles as a pass/fail check in a boot script.
 */
#include <EGL/egl.h>
#include <GLES2/gl2.h>

#include <stdio.h>

static int fail(const char *what) {
    printf("egltest: FAIL: %s (eglGetError=0x%x)\n", what, eglGetError());
    return 1;
}

int main(void) {
    EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (dpy == EGL_NO_DISPLAY)
        return fail("eglGetDisplay");

    EGLint major = 0, minor = 0;
    if (!eglInitialize(dpy, &major, &minor))
        return fail("eglInitialize");

    printf("egltest: EGL %d.%d\n", major, minor);
    printf("egltest: vendor=%s\n", (const char *)eglQueryString(dpy, EGL_VENDOR));
    printf("egltest: apis=%s\n",   eglQueryString(dpy, EGL_CLIENT_APIS));

    if (!eglBindAPI(EGL_OPENGL_ES_API))
        return fail("eglBindAPI(EGL_OPENGL_ES_API)");

    const EGLint cfg_attr[] = {
        EGL_SURFACE_TYPE,    EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE,   8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE,  8,
        EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };
    EGLConfig cfg = NULL;
    EGLint ncfg = 0;
    if (!eglChooseConfig(dpy, cfg_attr, &cfg, 1, &ncfg) || ncfg < 1)
        return fail("eglChooseConfig");

    const EGLint pb_attr[] = { EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE };
    EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pb_attr);
    if (surf == EGL_NO_SURFACE)
        return fail("eglCreatePbufferSurface");

    const EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
    if (ctx == EGL_NO_CONTEXT)
        return fail("eglCreateContext");

    if (!eglMakeCurrent(dpy, surf, surf, ctx))
        return fail("eglMakeCurrent");

    printf("egltest: GL_RENDERER=%s\n", (const char *)glGetString(GL_RENDERER));
    printf("egltest: GL_VERSION=%s\n",  (const char *)glGetString(GL_VERSION));

    /* 0.25 / 0.50 / 0.75 of full scale, the values the pixel check expects. */
    glClearColor(0.25f, 0.50f, 0.75f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glFinish();

    unsigned char px[4] = { 0, 0, 0, 0 };
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
    GLenum glerr = glGetError();
    printf("egltest: pixel=(%u,%u,%u,%u) glGetError=0x%x\n",
           px[0], px[1], px[2], px[3], (unsigned)glerr);

    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(dpy, ctx);
    eglDestroySurface(dpy, surf);
    eglTerminate(dpy);

    /* 0.25/0.50/0.75 of 255 ≈ 64/128/191; ±2 for the driver's rounding. */
    int ok = glerr == GL_NO_ERROR &&
             px[0] >= 62 && px[0] <= 66 &&
             px[1] >= 126 && px[1] <= 130 &&
             px[2] >= 189 && px[2] <= 193;
    printf("egltest: %s\n", ok ? "PASS" : "FAIL (pixel mismatch)");
    return ok ? 0 : 1;
}
