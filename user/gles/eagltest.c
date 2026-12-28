/*
 * PiZXNU: draws as an iOS program does, through iOS's OpenGLES.framework, which
 * loads our engine (engine/engine.c), and checks what comes out. In place of a
 * layer it has a window of its own, whose pictures it can look at. Runs on
 * iOS's libraries: see user/iosrun.c.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <pzlibc.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include "objc.h"

/* CoreFoundation */
extern id	CFNumberCreate(id allocator, int type, const void *value);
extern id	CFDictionaryCreateMutable(id allocator, int capacity,
		    const void *keys, const void *values);
extern void	CFDictionarySetValue(id dictionary, id key, id value);
extern const char	kCFTypeDictionaryKeyCallBacks[];
extern const char	kCFTypeDictionaryValueCallBacks[];
extern const id		kCFBooleanFalse;

typedef struct surface *surface_t;
extern surface_t	IOSurfaceCreate(id properties);
extern void		*IOSurfaceGetBaseAddress(surface_t surface);
extern size_t		IOSurfaceGetBytesPerRow(surface_t surface);
extern int		IOSurfaceLock(surface_t s, uint32_t options, uint32_t *seed);
extern int		IOSurfaceUnlock(surface_t s, uint32_t options, uint32_t *seed);

#define WIDTH	300		/* not a multiple of the unit's tiles */
#define HEIGHT	200
#define BGRA	0x42475241

struct window {				/* see engine/engine.c */
	uint32_t	version;
	int		(*attach)(struct window *w, uint32_t format,
			    const void *callbacks);
	void		(*detach)(struct window *w);
	surface_t	(*begin)(struct window *w);
	int		(*swap)(struct window *w, uint32_t flags);
	void		(*collect)(struct window *w);
	uint32_t	rest[32];
	surface_t	surfaces[2];
	int		attached, swaps;
};

static int	checks, failures;

static void
check(int ok, const char *what)
{
	checks++;
	if (!ok)
		failures++;
	printf("eagltest: %s%s\n", ok ? "" : "FAILED ", what);
	fflush(stdout);
}

static double
now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec * 1e-6;
}

static void
set(id dictionary, const char *key, int number)
{
	CFDictionarySetValue(dictionary, CFStringCreateWithCString(NULL, key,
	    0x600), CFNumberCreate(NULL, 3, &number));
}

static surface_t
make_surface(void)
{
	id d = CFDictionaryCreateMutable(NULL, 0, kCFTypeDictionaryKeyCallBacks,
	    kCFTypeDictionaryValueCallBacks);
	int row = (WIDTH * 4 + 63) & ~63;

	set(d, "IOSurfaceWidth", WIDTH);
	set(d, "IOSurfaceHeight", HEIGHT);
	set(d, "IOSurfaceBytesPerElement", 4);
	set(d, "IOSurfaceBytesPerRow", row);
	set(d, "IOSurfaceAllocSize", row * HEIGHT);
	set(d, "IOSurfacePixelFormat", BGRA);
	/* As a layer asks for them: this is what our kernel goes by. */
	CFDictionarySetValue(d, CFStringCreateWithCString(NULL,
	    "IOSurfaceMemoryRegion", 0x600), CFStringCreateWithCString(NULL,
	    "PurpleGfxMem", 0x600));
	CFDictionarySetValue(d, CFStringCreateWithCString(NULL,
	    "IOSurfaceTileMode", 0x600), kCFBooleanFalse);
	return IOSurfaceCreate(d);
}

static int
attach(struct window *w, uint32_t format, const void *callbacks)
{
	(void)callbacks;
	w->attached++;
	return format == BGRA;
}

static void
detach(struct window *w)
{
	w->attached--;
}

static surface_t
begin(struct window *w)
{
	return w->surfaces[w->swaps & 1];
}

static int
swap(struct window *w, uint32_t flags)
{
	(void)flags;
	w->swaps++;
	return 1;
}

static void
collect(struct window *w)
{
	(void)w;
}

static struct window window = {
	2, attach, detach, begin, swap, collect, { 0 }, { NULL, NULL }, 0, 0
};

static void *
native_window(id self, SEL name)
{
	(void)self;
	(void)name;
	return &window;
}

static id
no_properties(id self, SEL name)
{
	(void)self;
	(void)name;
	return NULL;
}

/* A pixel of the picture shown last; row 0 is the top one. */
static void
shown(int x, int y, unsigned rgb, const char *what)
{
	surface_t s = window.surfaces[(window.swaps - 1) & 1];
	const uint32_t *p;
	unsigned found;
	int i, ok = 1;

	IOSurfaceLock(s, 1, NULL);
	p = (const uint32_t *)((char *)IOSurfaceGetBaseAddress(s) +
	    y * IOSurfaceGetBytesPerRow(s)) + x;
	found = *p;
	IOSurfaceUnlock(s, 1, NULL);
	for (i = 0; i < 24; i += 8)
		ok &= abs((int)(found >> i & 255) - (int)(rgb >> i & 255)) < 10;
	if (!ok)
		printf("eagltest: %d,%d is %08x, not %06x\n", x, y, found, rgb);
	check(ok, what);
}

static id
make_context(int api, id group)
{
	id c = PLAIN(objc_getClass("EAGLContext"), "alloc");

	if (group != NULL)
		return ((id (*)(id, SEL, int, id))objc_msgSend)(c,
		    sel_registerName("initWithAPI:sharegroup:"), api, group);
	return ((id (*)(id, SEL, int))objc_msgSend)(c,
	    sel_registerName("initWithAPI:"), api);
}

static int
use(id context)
{
	return ((signed char (*)(id, SEL, id))objc_msgSend)(
	    objc_getClass("EAGLContext"),
	    sel_registerName("setCurrentContext:"), context);
}

static int
present(id context)
{
	return ((signed char (*)(id, SEL, unsigned))objc_msgSend)(context,
	    sel_registerName("presentRenderbuffer:"), GL_RENDERBUFFER);
}

static int
storage(id context, id drawable)
{
	return ((signed char (*)(id, SEL, unsigned, id))objc_msgSend)(context,
	    sel_registerName("renderbufferStorage:fromDrawable:"),
	    GL_RENDERBUFFER, drawable);
}

static GLuint
shader(GLenum kind, const char *source)
{
	GLuint s = glCreateShader(kind);
	GLint ok = 0;

	glShaderSource(s, 1, &source, NULL);
	glCompileShader(s);
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	check(ok, "a shader compiles");
	return s;
}

static void
draw_two(void)
{
	/* The upper left half of the picture, as a triangle. */
	static const GLfloat corners[] = { -1, -1, -1, 1, 1, 1 };
	GLuint p = glCreateProgram();
	GLint ok = 0;

	glAttachShader(p, shader(GL_VERTEX_SHADER,
	    "attribute vec4 position; void main() { gl_Position = position; }"));
	glAttachShader(p, shader(GL_FRAGMENT_SHADER,
	    "precision mediump float; uniform vec4 c;"
	    "void main() { gl_FragColor = c; }"));
	glBindAttribLocation(p, 0, "position");
	glLinkProgram(p);
	glGetProgramiv(p, GL_LINK_STATUS, &ok);
	check(ok, "a program links");
	glUseProgram(p);
	glUniform4f(glGetUniformLocation(p, "c"), 1, 0.5f, 0.25f, 1);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, corners);
	glEnableVertexAttribArray(0);
	glDrawArrays(GL_TRIANGLES, 0, 3);
}

/* The functions that only OpenGL ES 1 has. */
extern void	glMatrixMode(GLenum mode);
extern void	glLoadIdentity(void);
extern void	glOrthof(GLfloat, GLfloat, GLfloat, GLfloat, GLfloat, GLfloat);
extern void	glColor4f(GLfloat r, GLfloat g, GLfloat b, GLfloat a);
extern void	glEnableClientState(GLenum array);
extern void	glVertexPointer(GLint size, GLenum type, GLsizei stride,
		    const void *pointer);
extern void	glBindRenderbufferOES(GLenum target, GLuint name);
extern void	glGenRenderbuffersOES(GLsizei n, GLuint *names);
extern void	glBindFramebufferOES(GLenum target, GLuint name);
extern void	glGenFramebuffersOES(GLsizei n, GLuint *names);
extern void	glFramebufferRenderbufferOES(GLenum target, GLenum attachment,
		    GLenum kind, GLuint name);
extern GLenum	glCheckFramebufferStatusOES(GLenum target);

static void
draw_one(void)
{
	static const GLfloat corners[] = { 0, 0, 0, HEIGHT, WIDTH, HEIGHT };

	glMatrixMode(0x1701);			/* GL_PROJECTION */
	glLoadIdentity();
	glOrthof(0, WIDTH, 0, HEIGHT, -1, 1);
	glColor4f(1, 0.5f, 0.25f, 1);
	glEnableClientState(0x8074);		/* GL_VERTEX_ARRAY */
	glVertexPointer(2, GL_FLOAT, 0, corners);
	glDrawArrays(GL_TRIANGLES, 0, 3);
}

static void
test(int api, id drawable)
{
	GLuint framebuffer = 0, renderbuffer = 0;
	GLint width = 0, height = 0;
	double began = now();
	id context = make_context(api, NULL);
	int i, ok;

	printf("eagltest: OpenGL ES %d\n", api);
	check(context != NULL, "iOS makes a context");
	if (context == NULL)
		return;
	check(use(context), "it becomes current");
	printf("eagltest: %s, %s, %.0f ms\n", glGetString(GL_RENDERER),
	    glGetString(GL_VERSION), now() - began);
	if (api == 1) {
		glGenFramebuffersOES(1, &framebuffer);
		glBindFramebufferOES(GL_FRAMEBUFFER, framebuffer);
		glGenRenderbuffersOES(1, &renderbuffer);
		glBindRenderbufferOES(GL_RENDERBUFFER, renderbuffer);
	} else {
		glGenFramebuffers(1, &framebuffer);
		glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
		glGenRenderbuffers(1, &renderbuffer);
		glBindRenderbuffer(GL_RENDERBUFFER, renderbuffer);
	}
	check(storage(context, drawable), "a drawable gives storage");
	if (api == 1) {
		glFramebufferRenderbufferOES(GL_FRAMEBUFFER,
		    GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, renderbuffer);
		check(glCheckFramebufferStatusOES(GL_FRAMEBUFFER) ==
		    GL_FRAMEBUFFER_COMPLETE, "the framebuffer is complete");
	} else {
		glGetRenderbufferParameteriv(GL_RENDERBUFFER,
		    GL_RENDERBUFFER_WIDTH, &width);
		glGetRenderbufferParameteriv(GL_RENDERBUFFER,
		    GL_RENDERBUFFER_HEIGHT, &height);
		check(width == WIDTH && height == HEIGHT, "its size is right");
		glFramebufferRenderbuffer(GL_FRAMEBUFFER,
		    GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, renderbuffer);
		check(glCheckFramebufferStatus(GL_FRAMEBUFFER) ==
		    GL_FRAMEBUFFER_COMPLETE, "the framebuffer is complete");
	}
	glViewport(0, 0, WIDTH, HEIGHT);
	glClearColor(0, 0.5f, 1, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	if (api == 1)
		draw_one();
	else
		draw_two();
	check(present(context), "a picture is presented");
	shown(3, 3, 0xff8040, "the triangle is at the upper left");
	shown(WIDTH - 3, HEIGHT - 3, 0x0080ff, "the rest at the lower right");
	shown(WIDTH - 1, HEIGHT - 1, 0x0080ff, "up to the last pixel");

	began = now();
	for (ok = 1, i = 0; i < 100; i++) {
		glClearColor(i == 99, 0, 0, 1);
		glClear(GL_COLOR_BUFFER_BIT);
		ok &= present(context);
	}
	printf("eagltest: 100 pictures in %.0f ms\n", now() - began);
	check(ok, "a hundred more pictures");
	shown(WIDTH / 2, HEIGHT / 2, 0xff0000, "the last one is right");
	check(glGetError() == 0, "no errors");
	check(window.attached == 1, "the window is attached once");

	if (api == 2) {
		/* Another context sees the same objects. */
		id other = make_context(2, PLAIN(context, "sharegroup"));

		check(other != NULL && use(other), "a context that shares");
		check(glIsRenderbuffer(renderbuffer), "sees the renderbuffer");
		use(context);
		PLAIN(other, "release");
	}
	storage(context, NULL);
	check(window.attached == 0, "the window is let go");
	use(NULL);
	PLAIN(context, "release");
}

/*
 * PVRTC: the first rows of a picture have colour A of each word, here blue,
 * the others B, red. Bit 6 of a word's place is a row in the second half.
 */
static void
make_pvrtc(uint32_t *words, int count)
{
	int i;

	for (i = 0; i < count; i++) {
		words[2 * i] = i & 64 ? 0xffffffff : 0;
		words[2 * i + 1] = 0xfc00801e;
	}
}

static void
test_pvrtc(int api, id drawable)
{
	static const GLfloat corners[] = { -1, -1, 1, -1, -1, 1, 1, 1 };
	static uint32_t words[2 * 256 * 256];		/* 1024 x 1024 */
	id context = make_context(api, NULL);
	GLuint texture, framebuffer, renderbuffer, p;
	GLint count = 0, formats[64] = { 0 }, i, found = 0;
	double began;

	if (context == NULL || !use(context)) {
		check(0, "a context for textures");
		return;
	}
	check(strstr((const char *)glGetString(GL_EXTENSIONS),
	    "GL_IMG_texture_compression_pvrtc") != NULL, "PVRTC is offered");
	glGetIntegerv(GL_NUM_COMPRESSED_TEXTURE_FORMATS, &count);
	if (count <= 64)
		glGetIntegerv(GL_COMPRESSED_TEXTURE_FORMATS, formats);
	for (i = 0; i < 64; i++)
		found += formats[i] >= 0x8c00 && formats[i] <= 0x8c03;
	check(found == 4, "in four formats");
	glGenTextures(1, &texture);
	glBindTexture(GL_TEXTURE_2D, texture);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glCompressedTexImage2D(GL_TEXTURE_2D, 0, 0x8c02, 64, 48, 0, 1536,
	    words);
	check(glGetError() == GL_INVALID_VALUE, "not with 48 rows");
	glCompressedTexImage2D(GL_TEXTURE_2D, 0, 0x8c02, 64, 64, 0, 2047,
	    words);
	check(glGetError() == GL_INVALID_VALUE, "nor too few bytes");
	began = now();
	glCompressedTexImage2D(GL_TEXTURE_2D, 0, 0x8c02, 1024, 1024, 0,
	    sizeof(words), words);
	printf("eagltest: 1024 x 1024 of 4 bits in %.0f ms\n", now() - began);
	began = now();
	glCompressedTexImage2D(GL_TEXTURE_2D, 0, 0x8c01, 1024, 1024, 0,
	    sizeof(words) / 2, words);
	printf("eagltest: 1024 x 1024 of 2 bits in %.0f ms\n", now() - began);
	check(glGetError() == 0, "large ones");

	if (api == 2) {
		glGenFramebuffers(1, &framebuffer);
		glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
		glGenRenderbuffers(1, &renderbuffer);
		glBindRenderbuffer(GL_RENDERBUFFER, renderbuffer);
		storage(context, drawable);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER,
		    GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, renderbuffer);
		glViewport(0, 0, WIDTH, HEIGHT);
		p = glCreateProgram();
		glAttachShader(p, shader(GL_VERTEX_SHADER,
		    "attribute vec4 at; varying vec2 t; void main() {"
		    " t = at.xy * 0.5 + 0.5; gl_Position = at; }"));
		glAttachShader(p, shader(GL_FRAGMENT_SHADER,
		    "precision mediump float; varying vec2 t;"
		    "uniform sampler2D s;"
		    "void main() { gl_FragColor = texture2D(s, t); }"));
		glBindAttribLocation(p, 0, "at");
		glLinkProgram(p);
		glUseProgram(p);
		glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, corners);
		glEnableVertexAttribArray(0);
	}
	for (i = 0; i < 4; i++) {
		GLsizei size = 64 * 64 / (i & 1 ? 4 : 2);

		/* The app's own settings must not matter. */
		glPixelStorei(GL_UNPACK_ALIGNMENT, 8);
		memset(words, 0, (size_t)size);
		glCompressedTexImage2D(GL_TEXTURE_2D, 0, 0x8c00 + (GLenum)i,
		    64, 64, 0, size, words);
		make_pvrtc(words, size / 8);
		glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 64, 64,
		    0x8c00 + (GLenum)i, size, words);
		check(glGetError() == 0, "a texture, and new pixels for it");
		if (api != 2)
			continue;
		glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
		check(present(context), "it is presented");
		shown(WIDTH / 2, HEIGHT - 3 - HEIGHT / 8, 0x0000ff,
		    "its first rows are blue");
		shown(WIDTH / 2, 3 + HEIGHT / 8, 0xff0000, "its last ones red");
	}
	glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 32, 64, 0x8c02, 1024,
	    words);
	check(glGetError() == GL_INVALID_OPERATION, "no part of a level");
	if (api == 2)
		storage(context, NULL);
	use(NULL);
	PLAIN(context, "release");
}

/* Where it stopped, and in what, for tools/prefix's nm. */
static void
where(const char *what, uintptr_t address)
{
	Dl_info info = { 0 };

	dladdr((void *)address, &info);
	printf("eagltest: %s %08lx: %s + 0x%lx (%s)\n", what,
	    (unsigned long)address, info.dli_fname, (unsigned long)(address -
	    (uintptr_t)info.dli_fbase), info.dli_sname);
}

static void
stopped(int number, siginfo_t *why, void *context)
{
	/* ucontext_t's machine part: three words, then the registers. */
	const uintptr_t *r = *(uintptr_t **)((char *)context + 28) + 3;
	const uintptr_t *frame = (const uintptr_t *)r[7];
	int i;

	(void)why;
	printf("eagltest: signal %d, r0 %lx r1 %lx r2 %lx r3 %lx\n", number,
	    (long)r[0], (long)r[1], (long)r[2], (long)r[3]);
	where("pc", r[15]);
	where("lr", r[14]);
	for (i = 0; i < 12 && frame != NULL && ((uintptr_t)frame & 3) == 0;
	    i++) {
		where("called from", frame[1]);
		frame = (const uintptr_t *)frame[0];
	}
	fflush(stdout);
	_exit(3);
}

int
main(void)
{
	struct sigaction action = { .sa_flags = SA_SIGINFO };
	id pool = PLAIN(PLAIN(objc_getClass("NSAutoreleasePool"), "alloc"),
	    "init");
	id class = objc_allocateClassPair(objc_getClass("NSObject"),
	    "TestDrawable", 0), drawable;

	action.sa_sigaction = stopped;
	sigaction(SIGSEGV, &action, NULL);
	sigaction(SIGBUS, &action, NULL);
	sigaction(4 /* SIGILL */, &action, NULL);
	class_addMethod(class, sel_registerName("nativeWindow"),
	    (void *)native_window, "^v@:");
	class_addMethod(class, sel_registerName("drawableProperties"),
	    (void *)no_properties, "@@:");
	objc_registerClassPair(class);
	drawable = PLAIN(PLAIN(class, "alloc"), "init");
	window.surfaces[0] = make_surface();
	window.surfaces[1] = make_surface();
	check(window.surfaces[0] != NULL && window.surfaces[1] != NULL,
	    "surfaces");
	if (failures == 0) {
		test(2, drawable);
		test(1, drawable);
		test(2, drawable);
		test_pvrtc(1, drawable);
		test_pvrtc(2, drawable);
	}
	PLAIN(pool, "release");
	printf("eagltest: %s, %d checks, %d failed\n", failures ? "FAILED" :
	    "ok", checks, failures);
	fflush(stdout);
	return failures != 0;
}
