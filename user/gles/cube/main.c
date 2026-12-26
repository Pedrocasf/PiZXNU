/*
 * PiZXNU: a small app for iOS 4.2.1 that turns a cube with OpenGL ES 2.0, in a
 * CAEAGLLayer as any app has it, with a label of UIKit's on top that says how
 * many pictures a second there are. Written in C on the Objective-C runtime,
 * for want of a compiler with the old one's rules.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <pzlibc.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include "../objc.h"

extern int	UIApplicationMain(int argc, char **argv, id class, id delegate);

#define WIDTH	320
#define HEIGHT	480

struct rect {
	float	x, y, width, height;
};

static id	context, label;
static GLint	matrix;
static int	pictures, total;
static double	began, since;

static double
now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec * 1e-9;
}

static void
say(const char *text)
{
	int console = open("/dev/console", O_WRONLY);

	if (console >= 0) {
		(void)write(console, text, strlen(text));
		close(console);
	}
}

static GLuint
shader(GLenum kind, const char *source)
{
	GLuint s = glCreateShader(kind);
	GLint ok = 0;

	glShaderSource(s, 1, &source, NULL);
	glCompileShader(s);
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok)
		say("cube: FAILED, a shader does not compile\n");
	return s;
}

static void
prepare(void)
{
	/* Two triangles for each side: place, then colour. */
	static const signed char corners[6][4][3] = {
		{ { -1, -1, 1 }, { 1, -1, 1 }, { -1, 1, 1 }, { 1, 1, 1 } },
		{ { -1, -1, -1 }, { 1, -1, -1 }, { -1, 1, -1 }, { 1, 1, -1 } },
		{ { 1, -1, -1 }, { 1, 1, -1 }, { 1, -1, 1 }, { 1, 1, 1 } },
		{ { -1, -1, -1 }, { -1, 1, -1 }, { -1, -1, 1 }, { -1, 1, 1 } },
		{ { -1, 1, -1 }, { 1, 1, -1 }, { -1, 1, 1 }, { 1, 1, 1 } },
		{ { -1, -1, -1 }, { 1, -1, -1 }, { -1, -1, 1 }, { 1, -1, 1 } },
	};
	static const GLfloat colours[6][3] = {
		{ 0.9f, 0.2f, 0.2f }, { 0.2f, 0.7f, 0.9f }, { 0.3f, 0.8f, 0.3f },
		{ 0.9f, 0.8f, 0.2f }, { 0.7f, 0.3f, 0.8f }, { 0.9f, 0.5f, 0.1f },
	};
	static const unsigned char order[6] = { 0, 1, 2, 2, 1, 3 };
	static GLfloat vertices[36][6];
	GLuint buffer, p = glCreateProgram();
	GLint ok = 0;
	int side, i, k;

	for (side = 0; side < 6; side++) {
		for (i = 0; i < 6; i++) {
			for (k = 0; k < 3; k++) {
				vertices[side * 6 + i][k] =
				    corners[side][order[i]][k];
				vertices[side * 6 + i][k + 3] =
				    colours[side][k];
			}
		}
	}
	glGenBuffers(1, &buffer);
	glBindBuffer(GL_ARRAY_BUFFER, buffer);
	glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices,
	    GL_STATIC_DRAW);
	glAttachShader(p, shader(GL_VERTEX_SHADER,
	    "attribute vec4 position; attribute vec3 colour;\n"
	    "uniform mat4 matrix; varying vec3 c;\n"
	    "void main() { gl_Position = matrix * position; c = colour; }\n"));
	glAttachShader(p, shader(GL_FRAGMENT_SHADER,
	    "precision mediump float; varying vec3 c;\n"
	    "void main() { gl_FragColor = vec4(c, 1.0); }\n"));
	glBindAttribLocation(p, 0, "position");
	glBindAttribLocation(p, 1, "colour");
	glLinkProgram(p);
	glGetProgramiv(p, GL_LINK_STATUS, &ok);
	if (!ok)
		say("cube: FAILED, the program does not link\n");
	glUseProgram(p);
	matrix = glGetUniformLocation(p, "matrix");
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 24, (void *)0);
	glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 24, (void *)12);
	glEnableVertexAttribArray(0);
	glEnableVertexAttribArray(1);
	glEnable(GL_DEPTH_TEST);
	glViewport(0, 0, WIDTH, HEIGHT);
	glClearColor(0.05f, 0.08f, 0.2f, 1);
}

static void
draw(id self, SEL name, id link)
{
	float a = (float)(now() - began), b = a * 0.7f;
	float ca = cosf(a), sa = sinf(a), cb = cosf(b), sb = sinf(b);
	/* Turned about two axes, five away, seen through a lens. */
	const float turn[3][3] = {
		{ ca, sb * sa, cb * sa },
		{ 0, cb, -sb },
		{ -sa, sb * ca, cb * ca },
	};
	const float lens = 2.2f, near = 1, far = 10, away = 6;
	GLfloat m[16];
	char text[96];
	int i;

	(void)self; (void)name; (void)link;
	for (i = 0; i < 4; i++) {
		float x = i < 3 ? turn[0][i] : 0, y = i < 3 ? turn[1][i] : 0;
		float z = i < 3 ? turn[2][i] : -away;

		m[i * 4] = x * lens * HEIGHT / WIDTH;
		m[i * 4 + 1] = y * lens;
		m[i * 4 + 2] = -z * (far + near) / (far - near) -
		    (i == 3 ? 2 * far * near / (far - near) : 0);
		m[i * 4 + 3] = -z;
	}
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	glUniformMatrix4fv(matrix, 1, GL_FALSE, m);
	glDrawArrays(GL_TRIANGLES, 0, 36);
	if (!((signed char (*)(id, SEL, unsigned))objc_msgSend)(context,
	    sel_registerName("presentRenderbuffer:"), GL_RENDERBUFFER) &&
	    total == 0)
		say("cube: FAILED, no picture presented\n");
	pictures++;
	total++;
	if (now() - since >= 3) {
		snprintf(text, sizeof(text), "%.0f pictures a second",
		    pictures / (now() - since));
		((void (*)(id, SEL, id))objc_msgSend)(label,
		    sel_registerName("setText:"),
		    CFStringCreateWithCString(NULL, text, 0x600));
		snprintf(text, sizeof(text), "cube: %.1f pictures a second\n",
		    pictures / (now() - since));
		say(text);
		pictures = 0;
		since = now();
	}
}

static id
layer_class(id self, SEL name)
{
	(void)self;
	(void)name;
	return objc_getClass("CAEAGLLayer");
}

static id
with_frame(const char *class, struct rect frame)
{
	return ((id (*)(id, SEL, struct rect))objc_msgSend)(
	    PLAIN(objc_getClass(class), "alloc"),
	    sel_registerName("initWithFrame:"), frame);
}

static void
send(id object, const char *name, id value)
{
	((void (*)(id, SEL, id))objc_msgSend)(object, sel_registerName(name),
	    value);
}

static void
launched(id self, SEL name, id application)
{
	const struct rect all = { 0, 0, WIDTH, HEIGHT };
	id window = with_frame("UIWindow", all);
	id view = with_frame("CubeView", all), layer, link;
	GLuint framebuffer, colour, depth;

	(void)name; (void)application;
	say("cube: started\n");
	label = with_frame("UILabel", (struct rect){ 60, 430, 200, 28 });
	send(label, "setText:", CFStringCreateWithCString(NULL,
	    "OpenGL ES 2.0 on the Pi", 0x600));
	send(label, "setTextAlignment:", (id)1);
	send(window, "addSubview:", view);
	send(view, "addSubview:", label);
	PLAIN(window, "makeKeyAndVisible");
	layer = PLAIN(view, "layer");
	send(layer, "setOpaque:", (id)1);

	context = ((id (*)(id, SEL, int))objc_msgSend)(
	    PLAIN(objc_getClass("EAGLContext"), "alloc"),
	    sel_registerName("initWithAPI:"), 2);
	if (context == NULL) {
		say("cube: FAILED, no context\n");
		return;
	}
	send(objc_getClass("EAGLContext"), "setCurrentContext:", context);
	glGenFramebuffers(1, &framebuffer);
	glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
	glGenRenderbuffers(1, &depth);
	glBindRenderbuffer(GL_RENDERBUFFER, depth);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, WIDTH,
	    HEIGHT);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
	    GL_RENDERBUFFER, depth);
	glGenRenderbuffers(1, &colour);
	glBindRenderbuffer(GL_RENDERBUFFER, colour);
	if (!((signed char (*)(id, SEL, unsigned, id))objc_msgSend)(context,
	    sel_registerName("renderbufferStorage:fromDrawable:"),
	    GL_RENDERBUFFER, layer))
		say("cube: FAILED, the layer gives no storage\n");
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
	    GL_RENDERBUFFER, colour);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		say("cube: FAILED, the framebuffer is not complete\n");
	prepare();
	began = since = now();
	link = ((id (*)(id, SEL, id, SEL))objc_msgSend)(
	    objc_getClass("CADisplayLink"),
	    sel_registerName("displayLinkWithTarget:selector:"), self,
	    sel_registerName("draw:"));
	((void (*)(id, SEL, id, id))objc_msgSend)(link,
	    sel_registerName("addToRunLoop:forMode:"),
	    PLAIN(objc_getClass("NSRunLoop"), "currentRunLoop"),
	    CFStringCreateWithCString(NULL, "kCFRunLoopDefaultMode", 0x600));
}

int
main(int argc, char **argv)
{
	id class, pool = PLAIN(PLAIN(objc_getClass("NSAutoreleasePool"),
	    "alloc"), "init");

	class = objc_allocateClassPair(objc_getClass("UIView"), "CubeView", 0);
	class_addMethod(object_getClass(class), sel_registerName("layerClass"),
	    (void *)layer_class, "#@:");
	objc_registerClassPair(class);
	class = objc_allocateClassPair(objc_getClass("NSObject"),
	    "CubeDelegate", 0);
	class_addMethod(class, sel_registerName(
	    "applicationDidFinishLaunching:"), (void *)launched, "v@:@");
	class_addMethod(class, sel_registerName("draw:"), (void *)draw, "v@:@");
	objc_registerClassPair(class);
	(void)pool;
	return UIApplicationMain(argc, argv, NULL,
	    CFStringCreateWithCString(NULL, "CubeDelegate", 0x600));
}
