/*
 * Copyright 2026, rations.
 * Distributed under the terms of the MIT License.
 * SPDX-License-Identifier: MIT
 *
 * M10 probe (ARCHITECTURE §10.2): one offscreen OpenGL render through EGL,
 * written as a PPM, to compare radeonsi's picture with llvmpipe's.
 *
 *   m10_gl render <out.ppm>
 *   m10_gl compare <a.ppm> <b.ppm>
 *
 * render takes EGL's default display, as BGLView does, binds the OpenGL API,
 * makes a context current on a small pbuffer, and prints GL_VENDOR,
 * GL_RENDERER and GL_VERSION. It draws M5's picture (a square in one flat
 * colour, a triangle with interpolated colour, all corners on whole pixels)
 * with a GLSL program into a 256x256 RGBA8 framebuffer object, reads it back
 * with glReadPixels and writes it as a PPM, top row first.
 *
 * A BApplication is made first: Haiku's EGL driver draws into BBitmaps,
 * which need an app_server connection, as every BGLView program has.
 *
 * The driver's own messages are printed on stderr, as "gl message:" lines,
 * when the context offers glDebugMessageCallback (a debug context is asked
 * for, and done without if refused).
 *
 * compare passes when no channel of any pixel differs by more than 1, as in
 * M5's probe (a choice of these probes).
 */
#define GL_GLEXT_PROTOTYPES 1
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <Application.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>
#include <GL/glext.h>

#define SIZE 256

static int failed;

#define GL_CHECK(what) \
	do { \
		GLenum e_ = glGetError(); \
		if (e_ != GL_NO_ERROR) { \
			fprintf(stderr, "FAIL %s: GL error 0x%04x\n", what, e_); \
			failed = 1; \
			goto out; \
		} \
	} while (0)

static const char *vert_src =
	"#version 130\n"
	"in vec2 pixel;\n"
	"in vec3 colour;\n"
	"in float flat_flag;\n"
	"out vec3 smooth_colour;\n"
	"flat out vec3 flat_colour;\n"
	"flat out float use_flat;\n"
	"void main()\n"
	"{\n"
	"	gl_Position = vec4(pixel.x / 128.0 - 1.0, pixel.y / 128.0 - 1.0, 0.0, 1.0);\n"
	"	smooth_colour = colour;\n"
	"	flat_colour = colour;\n"
	"	use_flat = flat_flag;\n"
	"}\n";

static const char *frag_src =
	"#version 130\n"
	"in vec3 smooth_colour;\n"
	"flat in vec3 flat_colour;\n"
	"flat in float use_flat;\n"
	"out vec4 out_colour;\n"
	"void main()\n"
	"{\n"
	"	out_colour = vec4(use_flat > 0.5 ? flat_colour : smooth_colour, 1.0);\n"
	"}\n";

/* x, y in pixels; r, g, b; flat. Pixel coordinates x/128 - 1 are exact. */
static const GLfloat vertices[9][6] = {
	/* the square, two triangles */
	{ 16, 16, 1, 0.2f, 0, 1 }, { 112, 16, 1, 0.2f, 0, 1 }, { 16, 112, 1, 0.2f, 0, 1 },
	{ 112, 16, 1, 0.2f, 0, 1 }, { 112, 112, 1, 0.2f, 0, 1 }, { 16, 112, 1, 0.2f, 0, 1 },
	/* the triangle */
	{ 136, 16, 1, 0, 0, 0 }, { 240, 16, 0, 1, 0, 0 }, { 188, 240, 0, 0, 1, 0 },
};

static void APIENTRY
debug_message(GLenum source, GLenum type, GLuint id, GLenum severity,
	GLsizei length, const GLchar *message, const void *user)
{
	(void)source; (void)id; (void)length; (void)user;
	fprintf(stderr, "gl message: type 0x%04x severity 0x%04x: %s\n", type,
		severity, message);
}

static GLuint
compile(GLenum kind, const char *src, const char *name)
{
	GLuint shader = glCreateShader(kind);
	glShaderSource(shader, 1, &src, NULL);
	glCompileShader(shader);
	GLint ok = 0;
	glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[2048] = "";
		glGetShaderInfoLog(shader, sizeof(log), NULL, log);
		fprintf(stderr, "FAIL compiling the %s shader: %s\n", name, log);
		glDeleteShader(shader);
		return 0;
	}
	return shader;
}

static int
write_ppm(const char *path, const uint8_t *rgba)
{
	FILE *f = fopen(path, "wb");
	if (!f) {
		perror(path);
		return 1;
	}
	fprintf(f, "P6 %d %d 255\n", SIZE, SIZE);
	/* glReadPixels gives the bottom row first. */
	for (int y = SIZE - 1; y >= 0; y--) {
		for (int x = 0; x < SIZE; x++)
			fwrite(&rgba[(y * SIZE + x) * 4], 1, 3, f);
	}
	return fclose(f) ? (perror(path), 1) : 0;
}

static int
render(const char *path)
{
	EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	EGLContext ctx = EGL_NO_CONTEXT;
	EGLSurface surf = EGL_NO_SURFACE;
	GLuint vs = 0, fs = 0, prog = 0, vbo = 0, vao = 0, tex = 0, fbo = 0;
	uint8_t *pixels = NULL;
	EGLint major = 0, minor = 0;
	EGLConfig config;
	EGLint configs = 0;
	PFNGLDEBUGMESSAGECALLBACKPROC callback;
	GLint linked = 0;
	GLenum status;
	const GLsizei stride = sizeof(vertices[0]);

	if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, &major, &minor)) {
		fprintf(stderr, "FAIL eglInitialize: 0x%04x\n", eglGetError());
		return 1;
	}
	printf("EGL %d.%d, vendor %s\n", major, minor,
		eglQueryString(dpy, EGL_VENDOR));
	if (!eglBindAPI(EGL_OPENGL_API)) {
		fprintf(stderr, "FAIL eglBindAPI(EGL_OPENGL_API): 0x%04x\n",
			eglGetError());
		failed = 1;
		goto out;
	}

	static const EGLint config_attribs[] = {
		EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
		EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
		EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
		EGL_NONE,
	};
	if (!eglChooseConfig(dpy, config_attribs, &config, 1, &configs)
		|| configs < 1) {
		fprintf(stderr, "FAIL eglChooseConfig: none (0x%04x)\n",
			eglGetError());
		failed = 1;
		goto out;
	}

	static const EGLint debug_attribs[] = {
		EGL_CONTEXT_OPENGL_DEBUG, EGL_TRUE,
		EGL_NONE,
	};
	ctx = eglCreateContext(dpy, config, EGL_NO_CONTEXT, debug_attribs);
	if (ctx == EGL_NO_CONTEXT) {
		printf("no debug context (0x%04x), asking for a plain one\n",
			eglGetError());
		ctx = eglCreateContext(dpy, config, EGL_NO_CONTEXT, NULL);
	}
	if (ctx == EGL_NO_CONTEXT) {
		fprintf(stderr, "FAIL eglCreateContext: 0x%04x\n", eglGetError());
		failed = 1;
		goto out;
	}

	static const EGLint pbuffer_attribs[] = {
		EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE,
	};
	surf = eglCreatePbufferSurface(dpy, config, pbuffer_attribs);
	if (surf == EGL_NO_SURFACE) {
		fprintf(stderr, "FAIL eglCreatePbufferSurface: 0x%04x\n",
			eglGetError());
		failed = 1;
		goto out;
	}
	if (!eglMakeCurrent(dpy, surf, surf, ctx)) {
		fprintf(stderr, "FAIL eglMakeCurrent: 0x%04x\n", eglGetError());
		failed = 1;
		goto out;
	}

	printf("GL_VENDOR: %s\n", (const char *)glGetString(GL_VENDOR));
	printf("GL_RENDERER: %s\n", (const char *)glGetString(GL_RENDERER));
	printf("GL_VERSION: %s\n", (const char *)glGetString(GL_VERSION));

	callback = (PFNGLDEBUGMESSAGECALLBACKPROC)
		eglGetProcAddress("glDebugMessageCallback");
	if (callback) {
		glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
		callback(debug_message, NULL);
	}
	GL_CHECK("context setup");

	vs = compile(GL_VERTEX_SHADER, vert_src, "vertex");
	fs = compile(GL_FRAGMENT_SHADER, frag_src, "fragment");
	if (!vs || !fs) {
		failed = 1;
		goto out;
	}
	prog = glCreateProgram();
	glAttachShader(prog, vs);
	glAttachShader(prog, fs);
	glBindAttribLocation(prog, 0, "pixel");
	glBindAttribLocation(prog, 1, "colour");
	glBindAttribLocation(prog, 2, "flat_flag");
	glBindFragDataLocation(prog, 0, "out_colour");
	glLinkProgram(prog);
	glGetProgramiv(prog, GL_LINK_STATUS, &linked);
	if (!linked) {
		char log[2048] = "";
		glGetProgramInfoLog(prog, sizeof(log), NULL, log);
		fprintf(stderr, "FAIL linking: %s\n", log);
		failed = 1;
		goto out;
	}
	GL_CHECK("program");

	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SIZE, SIZE, 0, GL_RGBA,
		GL_UNSIGNED_BYTE, NULL);
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
		GL_TEXTURE_2D, tex, 0);
	status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
	if (status != GL_FRAMEBUFFER_COMPLETE) {
		fprintf(stderr, "FAIL framebuffer status 0x%04x\n", status);
		failed = 1;
		goto out;
	}
	GL_CHECK("framebuffer");

	glGenVertexArrays(1, &vao);
	glBindVertexArray(vao);
	glGenBuffers(1, &vbo);
	glBindBuffer(GL_ARRAY_BUFFER, vbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, stride, (void *)0);
	glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride,
		(void *)(2 * sizeof(GLfloat)));
	glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, stride,
		(void *)(5 * sizeof(GLfloat)));
	glEnableVertexAttribArray(0);
	glEnableVertexAttribArray(1);
	glEnableVertexAttribArray(2);
	GL_CHECK("vertices");

	glViewport(0, 0, SIZE, SIZE);
	glDisable(GL_DITHER);
	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	glUseProgram(prog);
	glDrawArrays(GL_TRIANGLES, 0, 9);
	GL_CHECK("draw");

	pixels = (uint8_t *)malloc(SIZE * SIZE * 4);
	if (!pixels) {
		fprintf(stderr, "FAIL out of memory\n");
		failed = 1;
		goto out;
	}
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	glReadPixels(0, 0, SIZE, SIZE, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
	GL_CHECK("glReadPixels");

	if (write_ppm(path, pixels))
		failed = 1;
	else
		printf("wrote %s\n", path);

out:
	free(pixels);
	if (ctx != EGL_NO_CONTEXT && surf != EGL_NO_SURFACE
		&& eglGetCurrentContext() == ctx) {
		glDeleteFramebuffers(1, &fbo);
		glDeleteTextures(1, &tex);
		glDeleteBuffers(1, &vbo);
		glDeleteVertexArrays(1, &vao);
		glDeleteProgram(prog);
		glDeleteShader(vs);
		glDeleteShader(fs);
	}
	eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	if (surf != EGL_NO_SURFACE)
		eglDestroySurface(dpy, surf);
	if (ctx != EGL_NO_CONTEXT)
		eglDestroyContext(dpy, ctx);
	eglTerminate(dpy);
	if (!failed)
		printf("render: done\n");
	return failed;
}

static uint8_t *
read_ppm(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f) {
		perror(path);
		return NULL;
	}
	int w = 0, h = 0, max = 0;
	uint8_t *rgb = NULL;
	if (fscanf(f, "P6 %d %d %d", &w, &h, &max) == 3 && w == SIZE
		&& h == SIZE && max == 255 && fgetc(f) != EOF) {
		rgb = (uint8_t *)malloc(SIZE * SIZE * 3);
		if (rgb && fread(rgb, 1, SIZE * SIZE * 3, f) != SIZE * SIZE * 3) {
			free(rgb);
			rgb = NULL;
		}
	}
	if (!rgb)
		fprintf(stderr, "%s: not a %dx%d PPM from this probe\n", path,
			SIZE, SIZE);
	fclose(f);
	return rgb;
}

static int
compare(const char *a_path, const char *b_path)
{
	uint8_t *a = read_ppm(a_path), *b = read_ppm(b_path);
	int result = 1;
	if (a && b) {
		int max_diff = 0, differ = 0, covered_a = 0, covered_b = 0;
		for (int i = 0; i < SIZE * SIZE; i++) {
			int pixel_differs = 0;
			if (a[3 * i] | a[3 * i + 1] | a[3 * i + 2])
				covered_a++;
			if (b[3 * i] | b[3 * i + 1] | b[3 * i + 2])
				covered_b++;
			for (int c = 0; c < 3; c++) {
				int d = abs(a[3 * i + c] - b[3 * i + c]);
				if (d > max_diff)
					max_diff = d;
				if (d)
					pixel_differs = 1;
			}
			differ += pixel_differs;
		}
		printf("pixels drawn: %d and %d; pixels that differ: %d; "
			"largest difference in a channel: %d\n", covered_a,
			covered_b, differ, max_diff);
		result = max_diff > 1;
		printf("%s\n", result ? "DIFFERENT" : "MATCH");
	}
	free(a);
	free(b);
	return result;
}

int
main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	if (argc == 3 && !strcmp(argv[1], "render")) {
		BApplication app("application/x-vnd.renku-gpu-m10-gl");
		return render(argv[2]);
	}
	if (argc == 4 && !strcmp(argv[1], "compare"))
		return compare(argv[2], argv[3]);
	fprintf(stderr, "usage: %s render <out.ppm> | compare <a.ppm> <b.ppm>\n",
		argv[0]);
	return 2;
}
