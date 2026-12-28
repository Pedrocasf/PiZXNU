/*
 * PiZXNU: draws with OpenGL ES 2.0 on a real Pi, checks what comes out, and
 * says how long it takes and how much memory. Runs on iOS's own C library:
 * see user/iosrun.c.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include "pzgl.h"

#define WIDTH	320
#define HEIGHT	480

static int	checks, failures;
static double	began;

static double
now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec * 1e-6;
}

/* What is in memory of this program now, in KB (TASK_BASIC_INFO). */
static unsigned
memory(void)
{
	extern unsigned mach_task_self_;
	extern int task_info(unsigned task, int kind, unsigned *info,
	    unsigned *count);
	unsigned info[8] = { 0 }, count = 8;

	(void)task_info(mach_task_self_, 4, info, &count);
	return info[2] / 1024;
}

/* Milliseconds since the last time, and the memory in use. */
static void
lap(const char *what)
{
	double t = now();

	printf("gltest: %-28s %8.1f ms, %u KB\n", what, t - began, memory());
	fflush(stdout);
	began = now();
}

static void
check(int ok, const char *what)
{
	checks++;
	if (!ok) {
		failures++;
		printf("gltest: FAILED %s (error 0x%x)\n", what, glGetError());
		fflush(stdout);
	}
}

static GLuint
compile(GLenum kind, const char *source)
{
	GLuint shader = glCreateShader(kind);
	GLint ok = 0;
	char log[512];

	glShaderSource(shader, 1, &source, NULL);
	glCompileShader(shader);
	glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		glGetShaderInfoLog(shader, sizeof(log), NULL, log);
		printf("gltest: shader: %s\n", log);
	}
	check(ok, "a shader compiles");
	return shader;
}

static GLuint
program(const char *vertex, const char *fragment)
{
	GLuint p = glCreateProgram();
	GLint ok = 0;
	char log[512];

	glAttachShader(p, compile(GL_VERTEX_SHADER, vertex));
	glAttachShader(p, compile(GL_FRAGMENT_SHADER, fragment));
	glBindAttribLocation(p, 0, "position");
	glBindAttribLocation(p, 1, "colour");
	glLinkProgram(p);
	glGetProgramiv(p, GL_LINK_STATUS, &ok);
	if (!ok) {
		glGetProgramInfoLog(p, sizeof(log), NULL, log);
		printf("gltest: program: %s\n", log);
	}
	check(ok, "a program links");
	glUseProgram(p);
	return p;
}

static int
near(const unsigned char *p, int r, int g, int b)
{
	return abs(p[0] - r) < 10 && abs(p[1] - g) < 10 && abs(p[2] - b) < 10;
}

static void
pixel(int x, int y, int r, int g, int b, const char *what)
{
	unsigned char p[4] = { 0 };
	int ok;

	glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
	ok = near(p, r, g, b);
	if (!ok)
		printf("gltest: %d,%d is %d %d %d, not %d %d %d\n", x, y, p[0],
		    p[1], p[2], r, g, b);
	check(ok, what);
}

static const char simple_vertex[] =
    "attribute vec4 position; attribute vec3 colour; varying vec3 c;\n"
    "void main() { gl_Position = position; c = colour; }\n";
static const char simple_fragment[] =
    "precision mediump float; varying vec3 c;\n"
    "void main() { gl_FragColor = vec4(c, 1.0); }\n";

/* About what a game has: a light, a texture and fog. */
static const char lit_vertex[] =
    "attribute vec4 position; attribute vec3 colour;\n"
    "uniform mat4 matrix; uniform vec3 light;\n"
    "varying vec2 uv; varying float bright; varying float far;\n"
    "void main() {\n"
    "  vec4 p = matrix * position;\n"
    "  vec3 n = normalize(colour);\n"
    "  bright = 0.2 + 0.8 * max(dot(n, normalize(light)), 0.0);\n"
    "  uv = position.xy * 0.5 + 0.5; far = clamp(p.z * 0.5, 0.0, 1.0);\n"
    "  gl_Position = p;\n"
    "}\n";
static const char lit_fragment[] =
    "precision mediump float;\n"
    "varying vec2 uv; varying float bright; varying float far;\n"
    "uniform sampler2D image; uniform vec4 fog; uniform float shine;\n"
    "void main() {\n"
    "  vec4 t = texture2D(image, uv);\n"
    "  vec3 c = t.rgb * bright + vec3(pow(bright, 8.0) * shine);\n"
    "  if (t.a < 0.1) discard;\n"
    "  for (int i = 0; i < 3; i++) c = c * 0.9 + 0.1 * c * c;\n"
    "  gl_FragColor = vec4(mix(c, fog.rgb, far * fog.a), 1.0);\n"
    "}\n";

static const GLfloat triangle[] = {
	 0.0f,  0.6667f, 0.0f,	1, 0, 0,
	-0.75f, -0.6667f, 0.0f,	0, 1, 0,
	 0.75f, -0.6667f, 0.0f,	0, 0, 1,
};
static const GLfloat square[] = {
	-1, -1, 0,	0, 0, 1,
	 1, -1, 0,	0, 0, 1,
	-1,  1, 0,	0, 0, 1,
	 1,  1, 0,	0, 0, 1,
};

static void
attributes(const GLfloat *from)
{
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 24, from);
	glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 24, from + 3);
	glEnableVertexAttribArray(0);
	glEnableVertexAttribArray(1);
}

static void
draw_things(void)
{
	static unsigned char image[64 * 64 * 4];
	static const GLfloat matrix[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0,
	    0, 0, 0, 1 };
	GLuint frame, colour, depth, texture, p;
	int i;

	glGenFramebuffers(1, &frame);
	glBindFramebuffer(GL_FRAMEBUFFER, frame);
	glGenRenderbuffers(1, &colour);
	glBindRenderbuffer(GL_RENDERBUFFER, colour);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8_OES, WIDTH, HEIGHT);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
	    GL_RENDERBUFFER, colour);
	glGenRenderbuffers(1, &depth);
	glBindRenderbuffer(GL_RENDERBUFFER, depth);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, WIDTH,
	    HEIGHT);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
	    GL_RENDERBUFFER, depth);
	check(glCheckFramebufferStatus(GL_FRAMEBUFFER) ==
	    GL_FRAMEBUFFER_COMPLETE, "a framebuffer");
	glViewport(0, 0, WIDTH, HEIGHT);
	lap("framebuffer");

	glClearColor(0.125f, 0.125f, 0.125f, 1);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	pixel(4, 4, 32, 32, 32, "a cleared picture");
	lap("clear and read a pixel");

	program(simple_vertex, simple_fragment);
	lap("compile a simple program");
	attributes(triangle);
	glDrawArrays(GL_TRIANGLES, 0, 3);
	glFinish();
	lap("first drawing with it");
	/* OpenGL counts from the bottom. */
	pixel(4, 4, 32, 32, 32, "outside of the triangle");
	pixel(160, 387, 246, 5, 5, "its red corner");
	pixel(50, 84, 4, 242, 10, "its green corner");
	pixel(270, 84, 4, 10, 242, "its blue corner");
	pixel(160, 186, 85, 85, 85, "its middle");
	lap("read pixels");
	for (i = 0; i < 100; i++) {
		glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
		glDrawArrays(GL_TRIANGLES, 0, 3);
		glFlush();
	}
	glFinish();
	lap("100 pictures");

	p = program(lit_vertex, lit_fragment);
	lap("compile a game's program");
	for (i = 0; i < 64 * 64; i++) {
		int odd = (i / 8 ^ i / 512) & 1;

		image[4 * i] = odd ? 200 : 40;
		image[4 * i + 1] = 100;
		image[4 * i + 2] = odd ? 40 : 200;
		image[4 * i + 3] = 255;
	}
	glGenTextures(1, &texture);
	glBindTexture(GL_TEXTURE_2D, texture);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 64, 64, 0, GL_RGBA,
	    GL_UNSIGNED_BYTE, image);
	glGenerateMipmap(GL_TEXTURE_2D);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	lap("texture");
	glUniformMatrix4fv(glGetUniformLocation(p, "matrix"), 1, GL_FALSE,
	    matrix);
	glUniform3f(glGetUniformLocation(p, "light"), 0, 0, 1);
	glUniform4f(glGetUniformLocation(p, "fog"), 1, 1, 1, 0);
	glUniform1i(glGetUniformLocation(p, "image"), 0);
	glEnable(GL_DEPTH_TEST);
	attributes(square);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	glFinish();
	lap("first drawing with it");
	/* c = c * 0.9 + c * c * 0.1, three times */
	pixel(20, 30, 32, 86, 188, "one field of the texture");
	pixel(60, 30, 188, 86, 32, "the next field");
	lap("read pixels");
	for (i = 0; i < 100; i++) {
		glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
		glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
		glFlush();
	}
	glFinish();
	lap("100 full pictures");
	check(glGetError() == GL_NO_ERROR, "no errors");
}

int
main(void)
{
	struct pzgl *context;

	printf("gltest: start\n");
	began = now();
	context = pzgl_create(2, NULL);
	if (context == NULL) {
		printf("gltest: no 3D unit\n");
		return 1;
	}
	check(pzgl_use(context), "use the context");
	lap("context");
	printf("gltest: %s, %s\n", (const char *)glGetString(GL_RENDERER),
	    (const char *)glGetString(GL_VERSION));
	draw_things();
	pzgl_use(NULL);
	pzgl_destroy(context);
	lap("the end");
	if (failures)
		printf("gltest: FAILED %d of %d checks\n", failures, checks);
	else
		printf("gltest: ok (%d checks)\n", checks);
	return failures != 0;
}
