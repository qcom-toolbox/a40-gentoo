/*
 * a40-gltest: headless GPU check for Panfrost on the Galaxy A40.
 *
 * Opens EGL on the surfaceless platform (uses the first DRM render node,
 * /dev/dri/renderD128 = Panfrost), prints the GL vendor/renderer/version,
 * draws a red triangle on blue into a 256x256 FBO with GLES 2, reads the
 * pixels back and checks them. Does not touch the display or X11.
 *
 *   gcc -O2 -o a40-gltest a40-gltest.c -lEGL -lGLESv2
 *   ./a40-gltest            (exit 0 = rendered correctly)
 */
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define W 256
#define H 256

static GLuint shader(GLenum type, const char *src)
{
	GLuint s = glCreateShader(type);
	GLint ok;
	glShaderSource(s, 1, &src, NULL);
	glCompileShader(s);
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) { char log[512]; glGetShaderInfoLog(s, sizeof log, NULL, log); fprintf(stderr, "shader: %s\n", log); exit(1); }
	return s;
}

int main(void)
{
	PFNEGLGETPLATFORMDISPLAYEXTPROC getdpy =
		(PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
	EGLDisplay d = getdpy ? getdpy(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL) : EGL_NO_DISPLAY;
	EGLint maj, min, n;
	if (d == EGL_NO_DISPLAY || !eglInitialize(d, &maj, &min)) { fprintf(stderr, "EGL init failed\n"); return 1; }
	printf("EGL %d.%d  vendor: %s\n", maj, min, eglQueryString(d, EGL_VENDOR));

	EGLint cattr[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
			   EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE };
	EGLConfig cfg;
	eglBindAPI(EGL_OPENGL_ES_API);
	if (!eglChooseConfig(d, cattr, &cfg, 1, &n) || n < 1) {
		/* surfaceless may offer no pbuffer configs: fall back to no config */
		cfg = EGL_NO_CONFIG_KHR;
	}
	EGLint xattr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	EGLContext c = eglCreateContext(d, cfg, EGL_NO_CONTEXT, xattr);
	if (c == EGL_NO_CONTEXT || !eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, c)) {
		fprintf(stderr, "context failed: 0x%x\n", eglGetError()); return 1;
	}
	printf("GL_VENDOR:   %s\nGL_RENDERER: %s\nGL_VERSION:  %s\n",
	       glGetString(GL_VENDOR), glGetString(GL_RENDERER), glGetString(GL_VERSION));

	GLuint tex, fbo;
	glGenTextures(1, &tex); glBindTexture(GL_TEXTURE_2D, tex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	glGenFramebuffers(1, &fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { fprintf(stderr, "FBO incomplete\n"); return 1; }

	GLuint p = glCreateProgram();
	glAttachShader(p, shader(GL_VERTEX_SHADER, "attribute vec2 a; void main(){gl_Position=vec4(a,0.0,1.0);}"));
	glAttachShader(p, shader(GL_FRAGMENT_SHADER, "precision mediump float; void main(){gl_FragColor=vec4(1.0,0.0,0.0,1.0);}"));
	glBindAttribLocation(p, 0, "a");
	glLinkProgram(p); glUseProgram(p);
	static const GLfloat v[] = { -0.8f, -0.8f, 0.8f, -0.8f, 0.0f, 0.8f };
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, v); glEnableVertexAttribArray(0);
	glViewport(0, 0, W, H);

	/* time 200 frames to get a rough throughput number */
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (int i = 0; i < 200; i++) {
		glClearColor(0.0f, 0.0f, 1.0f, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT);
		glDrawArrays(GL_TRIANGLES, 0, 3);
	}
	static unsigned char px[W * H * 4];
	glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	double ms = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;

	unsigned char *ctr = &px[((H / 2) * W + W / 2) * 4], *cor = &px[0];
	printf("center pixel: %3u %3u %3u (want 255 0 0)\n", ctr[0], ctr[1], ctr[2]);
	printf("corner pixel: %3u %3u %3u (want 0 0 255)\n", cor[0], cor[1], cor[2]);
	printf("200 frames in %.1f ms\n", ms);
	int ok = ctr[0] > 200 && ctr[1] < 50 && ctr[2] < 50 && cor[0] < 50 && cor[1] < 50 && cor[2] > 200;
	printf("%s\n", ok ? "RESULT: OK" : "RESULT: WRONG PIXELS");

	/*
	 * Fill rate at the A40 panel size: 60 full-screen quads into a
	 * 1080x2340 FBO, timed with glFinish. A Mali-G71 MP2 writes about one
	 * pixel per clock per core, so Mpix/s / 2 roughly gives the core clock
	 * in MHz (a lower bound: blending, cache and memory limits cut it).
	 */
	GLuint tex2, fbo2;
	glGenTextures(1, &tex2); glBindTexture(GL_TEXTURE_2D, tex2);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1080, 2340, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	glGenFramebuffers(1, &fbo2); glBindFramebuffer(GL_FRAMEBUFFER, fbo2);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex2, 0);
	static const GLfloat q[] = { -1, -1, 1, -1, -1, 1, 1, 1 };
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, q);
	glViewport(0, 0, 1080, 2340);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); glFinish();	/* warm up */
	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (int i = 0; i < 60; i++) glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	glFinish();
	clock_gettime(CLOCK_MONOTONIC, &t1);
	ms = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
	double mpix = 60.0 * 1080 * 2340 / (ms * 1e3);
	printf("fill: 60 x 1080x2340 in %.1f ms = %.0f Mpix/s (~%.0f MHz if 1 px/clk/core)\n", ms, mpix, mpix / 2);

	/* full-screen readback: what a compositor pays per frame to copy a GPU frame to a dumb buffer */
	static unsigned char big[1080 * 2340 * 4];
	glReadPixels(0, 0, 1080, 2340, GL_RGBA, GL_UNSIGNED_BYTE, big);	/* warm up */
	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (int i = 0; i < 10; i++) {
		glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
		glReadPixels(0, 0, 1080, 2340, GL_RGBA, GL_UNSIGNED_BYTE, big);
	}
	clock_gettime(CLOCK_MONOTONIC, &t1);
	ms = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
	printf("draw+readback 1080x2340: %.1f ms per frame (max %.0f fps)\n", ms / 10, 10000.0 / ms);
	return ok ? 0 : 2;
}
