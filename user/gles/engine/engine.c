/*
 * PiZXNU: OpenGL ES for iOS 4.2.1 on the Pi's 3D unit.
 *
 * iOS's OpenGLES.framework has no OpenGL of its own. It looks for an engine at
 * GLEngine.bundle/GLEngine in its folder: this one, which is Mesa and what is
 * here. The framework calls 18 functions named gli..., and hands on each
 * OpenGL call through a table that we fill in. Nothing of this was published;
 * it was worked out from the calls that iOS makes. See docs/PORTING.md.
 */
#include <pzlibc.h>
#include <stdbool.h>
#include "main/glheader.h"
#include "main/mtypes.h"
#include "main/context.h"
#include "main/errors.h"
#include "main/fbobject.h"
#include "main/renderbuffer.h"
#include "main/teximage.h"
#include "main/texobj.h"
#include "glapi/glapi.h"
#include "pipe/p_context.h"
#include "pipe/p_screen.h"
#include "util/format/u_format.h"
#include "util/u_inlines.h"
#include "frontend/api.h"
#include "frontend/winsys_handle.h"
#include "state_tracker/st_context.h"
#include "state_tracker/st_cb_bitmap.h"
#include "state_tracker/st_cb_fbo.h"
#include "../pzgl.h"
#include "pvrtc.h"
#include "renderer.h"

#define EXPORT	__attribute__((visibility("default")))
#define SAY(...) (fprintf(stderr, "GLEngine: " __VA_ARGS__), fputc('\n', stderr))

/* ---- What iOS has ---- */

/* IOSurface.framework */
typedef struct surface *surface_t;
extern uint32_t		IOSurfaceGetID(surface_t surface);
extern size_t		IOSurfaceGetWidth(surface_t surface);
extern size_t		IOSurfaceGetHeight(surface_t surface);
extern size_t		IOSurfaceGetBytesPerRow(surface_t surface);

/* A layer, or whatever else shows pictures. QuartzCore makes them. */
struct window {
	uint32_t	version;		/* 2 */
	int		(*attach)(struct window *w, uint32_t format,
			    const void *callbacks);
	void		(*detach)(struct window *w);
	/* The picture to draw next. Waits until there is one. */
	surface_t	(*begin)(struct window *w);
	int		(*swap)(struct window *w, uint32_t flags);
	void		(*collect)(struct window *w);
};
#define FORMAT_BGRA	0x42475241u		/* 'BGRA' */

/*
 * libGFXShared wants a renderer, which it loads itself: see renderer.c. These
 * functions of its would find the renderers' services in the kernel.
 */
extern void	gfxInitializeLibrary(const void *services, unsigned first,
		    unsigned count, void *display_mask, void *service,
		    void *other, uint32_t flags);
extern void	gfxPluginConnectAll(void);

struct pixel_format {
	struct pixel_format	*next;
	uint32_t		renderer;	/* a DEVICE_ID */
	uint32_t		flags;
	uint32_t		rest[10];
};
#define PIXEL_ACCELERATED	0x100u

/* The part of an EAGLContext with the table begins 0x10 before it. */
#define TABLE_START	0x10
#define TABLE_BYTES	0xd24

/* ---- Contexts ---- */

/* A renderbuffer whose picture goes to a window. */
#define PICTURES	4	/* a layer has up to three */
struct view {
	struct view		*next;
	struct gl_renderbuffer	*buffer;	/* referenced */
	struct window		*window;	/* attached */
	surface_t		surface;	/* begun, not swapped */
	unsigned		width, height, turn;
	struct {
		uint32_t		id;
		struct pipe_resource	*resource;
	}			pictures[PICTURES];
};

struct engine {
	struct engine		*next;
	const void		*group;		/* who shares objects */
	struct pzgl		*context;
	struct gl_context	*mesa;
	void			**functions;	/* Mesa's */
	const int16_t		*offsets;	/* into those, for this API */
	/* The owner's, and one for each thread that has it current. */
	volatile int		users;
	struct view		*views;
	char			*extensions;	/* Mesa's and ours */
};

struct function {
	uint32_t	place;
	const char	*name;
	void		*call;
};

static pthread_key_t	current;
static pthread_mutex_t	lock = PTHREAD_MUTEX_INITIALIZER;
static struct engine	*engines;		/* under the lock */

static void		enter(struct engine *e);

/*
 * The framework does not say when a thread changes its context: the first call
 * with another one tells.
 */
#define ENTER(e)	do {						\
	if (__builtin_expect(pthread_getspecific(current) != (e), 0))	\
		enter(e);						\
} while (0)
#define FUNCTION(e, i)	((e)->functions[(e)->offsets[i]])

#include "table.inc"

static int16_t		offsets[2][FUNCTIONS];	/* OpenGL ES 1 and 2 */
static bool		offsets_known[2];	/* under the lock */

static void
drop(struct engine *e)
{
	if (__sync_sub_and_fetch(&e->users, 1) == 0) {
		pzgl_destroy(e->context);
		free(e->extensions);
		free(e);
	}
}

static void
enter(struct engine *e)
{
	struct engine *old = pthread_getspecific(current);

	if (e != NULL)
		__sync_add_and_fetch(&e->users, 1);
	if (!pzgl_use(e != NULL ? e->context : NULL))
		SAY("cannot use a context");
	pthread_setspecific(current, e);
	if (old != NULL)
		drop(old);
}

static void
thread_ends(void *e)
{
	pzgl_use(NULL);
	drop(e);
}

static int
nothing(void)
{
	return 0;
}

/* Where Mesa has each function; -1 if it does not for this API. */
static void
find_functions(struct engine *e, int16_t *where)
{
	static const char *const endings[] = { "", "OES", "EXT" };
	/* An entry that no OpenGL ES has shows how those look. */
	void *none = e->functions[_glapi_get_proc_offset("glNewList")];
	unsigned i, k;

	for (i = 0; i < FUNCTIONS; i++) {
		char base[64], name[72];
		size_t length = strlen(functions[i].name);

		strcpy(base, functions[i].name);
		if (length > 3 && strcmp(base + length - 3, "OES") == 0)
			base[length - 3] = 0;
		where[i] = -1;
		for (k = 0; k < 3 && where[i] < 0; k++) {
			int offset;

			snprintf(name, sizeof(name), "%s%s", base, endings[k]);
			offset = _glapi_get_proc_offset(name);
			if (offset >= 0 && e->functions[offset] != none)
				where[i] = (int16_t)offset;
		}
	}
}

static void
fill_table(struct engine *e, void **table)
{
	unsigned i;

	for (i = 0; i < TABLE_BYTES / sizeof(table[0]); i++)
		table[i] = (void *)nothing;
	for (i = 0; i < FUNCTIONS; i++) {
		if (e->offsets[i] >= 0)
			table[(functions[i].place - TABLE_START) / 4] =
			    functions[i].call;
	}
}

/* ---- PVRTC textures, which only we have ---- */

#define PVRTC_EXTENSION	"GL_IMG_texture_compression_pvrtc"

/* GL_COMPRESSED_...: RGB with 4 and 2 bits, then RGBA. */
static const GLint pvrtc_formats[] = { 0x8c00, 0x8c01, 0x8c02, 0x8c03 };
#define PVRTC_FORMATS	4
#define IS_PVRTC(f)	((f) >= 0x8c00 && (f) <= 0x8c03)
#define PVRTC_BITS(f)	((f) & 1 ? 2 : 4)
#define PVRTC_ALPHA(f)	(((f) & 2) != 0)

static const GLubyte *
call_glGetString(struct engine *e, GLenum name)
{
	const char *mesa = (const char *)mesa_glGetString(e, name);

	if (name != GL_EXTENSIONS || mesa == NULL)
		return (const GLubyte *)mesa;
	if (e->extensions == NULL) {
		size_t size = strlen(mesa) + sizeof(" " PVRTC_EXTENSION " ");

		e->extensions = malloc(size);
		if (e->extensions == NULL)
			return (const GLubyte *)mesa;
		snprintf(e->extensions, size, "%s%s" PVRTC_EXTENSION " ", mesa,
		    mesa[0] != 0 && mesa[strlen(mesa) - 1] != ' ' ? " " : "");
	}
	return (const GLubyte *)e->extensions;
}

static void
call_glGetIntegerv(struct engine *e, GLenum name, GLint *values)
{
	GLint count = 0;

	mesa_glGetIntegerv(e, name, values);
	if (name == GL_NUM_COMPRESSED_TEXTURE_FORMATS) {
		*values += PVRTC_FORMATS;
	} else if (name == GL_COMPRESSED_TEXTURE_FORMATS) {
		mesa_glGetIntegerv(e, GL_NUM_COMPRESSED_TEXTURE_FORMATS,
		    &count);
		memcpy(values + count, pvrtc_formats, sizeof(pvrtc_formats));
	}
}

/*
 * As plain pixels, for all of a level: a new one, or what is in it. Without
 * alpha 16 bits are enough, and take half of the memory.
 */
static void
pvrtc_level(struct engine *e, GLenum target, GLint level, bool new,
    GLsizei width, GLsizei height, GLenum format, GLsizei size,
    const void *data, const char *who)
{
	struct gl_context *mesa = e->mesa;
	struct gl_pixelstore_attrib *unpack = &mesa->Unpack, old = *unpack;
	bool small = !PVRTC_ALPHA(format);
	GLenum base = small ? GL_RGB : GL_RGBA;
	GLenum type = small ? GL_UNSIGNED_SHORT_5_6_5 : GL_UNSIGNED_BYTE;
	void *pixels = NULL;

	/* At most what the 3D unit can have. */
	if (width <= 0 || height <= 0 || width > 2048 || height > 2048 ||
	    (width & (width - 1)) != 0 || (height & (height - 1)) != 0 ||
	    size < 0 || (size_t)size != pvrtc_size(PVRTC_BITS(format),
	    (unsigned)width, (unsigned)height)) {
		_mesa_error(mesa, GL_INVALID_VALUE, "%s(%d x %d, %d bytes)",
		    who, width, height, size);
		return;
	}
	if (data != NULL) {
		pixels = malloc((size_t)width * (size_t)height *
		    (small ? 2 : 4));
		if (pixels == NULL || !pvrtc_unpack(data, PVRTC_BITS(format),
		    (unsigned)width, (unsigned)height, small, pixels)) {
			free(pixels);
			_mesa_error(mesa, GL_OUT_OF_MEMORY, "%s", who);
			return;
		}
	}
	/* What the app has set for its own pictures is not for these. */
	unpack->Alignment = 1;
	unpack->RowLength = unpack->SkipPixels = unpack->SkipRows = 0;
	if (new)
		call_glTexImage2D(e, target, level, (GLint)base, width,
		    height, 0, base, type, pixels);
	else if (pixels != NULL)
		call_glTexSubImage2D(e, target, level, 0, 0, width, height,
		    base, type, pixels);
	unpack->Alignment = old.Alignment;
	unpack->RowLength = old.RowLength;
	unpack->SkipPixels = old.SkipPixels;
	unpack->SkipRows = old.SkipRows;
	free(pixels);
}

static void
call_glCompressedTexImage2D(struct engine *e, GLenum target, GLint level,
    GLenum format, GLsizei width, GLsizei height, GLint border, GLsizei size,
    const void *data)
{
	if (!IS_PVRTC(format)) {
		mesa_glCompressedTexImage2D(e, target, level, format, width,
		    height, border, size, data);
		return;
	}
	ENTER(e);
	if (border != 0) {
		_mesa_error(e->mesa, GL_INVALID_VALUE,
		    "glCompressedTexImage2D(border)");
		return;
	}
	pvrtc_level(e, target, level, true, width, height, format, size, data,
	    "glCompressedTexImage2D");
}

/* Only a whole level can change. */
static void
call_glCompressedTexSubImage2D(struct engine *e, GLenum target, GLint level,
    GLint x, GLint y, GLsizei width, GLsizei height, GLenum format,
    GLsizei size, const void *data)
{
	struct gl_texture_object *texture;
	struct gl_texture_image *image = NULL;

	if (!IS_PVRTC(format)) {
		mesa_glCompressedTexSubImage2D(e, target, level, x, y, width,
		    height, format, size, data);
		return;
	}
	ENTER(e);
	if (target != GL_TEXTURE_2D && (target <
	    GL_TEXTURE_CUBE_MAP_POSITIVE_X || target >
	    GL_TEXTURE_CUBE_MAP_NEGATIVE_Z)) {
		_mesa_error(e->mesa, GL_INVALID_ENUM,
		    "glCompressedTexSubImage2D(target)");
		return;
	}
	if (level < 0 || level >= MAX_TEXTURE_LEVELS) {
		_mesa_error(e->mesa, GL_INVALID_VALUE,
		    "glCompressedTexSubImage2D(level)");
		return;
	}
	texture = _mesa_get_current_tex_object(e->mesa, target);
	if (texture != NULL)
		image = _mesa_select_tex_image(texture, target, level);
	if (image == NULL || x != 0 || y != 0 ||
	    width != (GLsizei)image->Width ||
	    height != (GLsizei)image->Height) {
		_mesa_error(e->mesa, GL_INVALID_OPERATION,
		    "glCompressedTexSubImage2D(not the whole level)");
		return;
	}
	pvrtc_level(e, target, level, false, width, height, format, size, data,
	    "glCompressedTexSubImage2D");
}

/* ---- Windows ---- */

static void
close_view(struct view *v)
{
	unsigned i;

	v->window->detach(v->window);
	for (i = 0; i < PICTURES; i++)
		pipe_resource_reference(&v->pictures[i].resource, NULL);
	_mesa_reference_renderbuffer(&v->buffer, NULL);
	free(v);
}

/* Closes those of deleted renderbuffers, of this one, or all. */
static void
close_views(struct engine *e, const struct gl_renderbuffer *buffer,
    const struct window *window, bool all)
{
	struct view **p = &e->views, *v;

	while ((v = *p) != NULL) {
		if (all || v->buffer == buffer || v->window == window ||
		    _mesa_lookup_renderbuffer(e->mesa, v->buffer->Name) !=
		    v->buffer) {
			*p = v->next;
			close_view(v);
		} else {
			p = &v->next;
		}
	}
}

/* The surface as something that the 3D unit can draw into. */
static struct pipe_resource *
open_picture(struct pipe_screen *screen, struct view *v)
{
	const enum pipe_format format = PIPE_FORMAT_B8G8R8A8_UNORM;
	uint32_t id = IOSurfaceGetID(v->surface);
	struct pipe_resource like = { 0 };
	struct winsys_handle handle = { 0 };
	unsigned i;

	for (i = 0; i < PICTURES; i++) {
		if (v->pictures[i].resource != NULL && v->pictures[i].id == id)
			return v->pictures[i].resource;
	}
	handle.type = WINSYS_HANDLE_TYPE_SHARED;
	handle.handle = id;
	handle.stride = (unsigned)IOSurfaceGetBytesPerRow(v->surface);
	like.target = PIPE_TEXTURE_2D;
	like.format = format;
	/* As wide as its rows: the unit has no other way to tell. */
	like.width0 = handle.stride / util_format_get_blocksize(format);
	like.height0 = (uint16_t)v->height;
	like.depth0 = like.array_size = 1;
	like.bind = PIPE_BIND_RENDER_TARGET;
	i = v->turn++ % PICTURES;
	pipe_resource_reference(&v->pictures[i].resource, NULL);
	v->pictures[i].id = id;
	v->pictures[i].resource = screen->resource_from_handle(screen, &like,
	    &handle, PIPE_HANDLE_USAGE_FRAMEBUFFER_WRITE);
	return v->pictures[i].resource;
}

/* OpenGL's rows go up, those of a surface down. */
static bool
draw_picture(struct engine *e, struct view *v)
{
	struct st_context *st = st_context(e->mesa);
	struct st_renderbuffer *from = st_renderbuffer(v->buffer);
	struct pipe_context *pipe = st->pipe;
	struct pipe_screen *screen = pipe->screen;
	struct pipe_fence_handle *fence = NULL;
	struct pipe_blit_info blit = { 0 };
	struct pipe_resource *to;

	if (from->texture == NULL)
		return false;
	to = open_picture(screen, v);
	if (to == NULL)
		return false;
	FLUSH_VERTICES(e->mesa, 0);
	st_flush_bitmap_cache(st);
	blit.src.resource = from->texture;
	blit.src.format = from->texture->format;
	blit.src.box.y = (int)v->height;
	blit.src.box.width = (int)v->width;
	blit.src.box.height = -(int)v->height;
	blit.src.box.depth = 1;
	blit.dst.resource = to;
	blit.dst.format = to->format;
	blit.dst.box.width = (int)v->width;
	blit.dst.box.height = (int)v->height;
	blit.dst.box.depth = 1;
	blit.mask = PIPE_MASK_RGBA;
	blit.filter = PIPE_TEX_FILTER_NEAREST;
	pipe->blit(pipe, &blit);
	pipe->flush(pipe, &fence, 0);
	if (fence != NULL) {
		/* Whoever shows the picture does not wait for the unit. */
		screen->fence_finish(screen, NULL, fence, PIPE_TIMEOUT_INFINITE);
		screen->fence_reference(screen, &fence, NULL);
	}
	return true;
}

/* ---- What the framework calls ---- */

EXPORT void
gliInitializeLibrary(void)
{
	static bool done;
	Dl_info own;

	if (done)
		return;
	done = true;
	/*
	 * The framework unloads the engine with its last context and may load
	 * it again. Mesa does not expect that, nor do threads that remember a
	 * context, so it stays.
	 */
	if (dladdr((void *)gliInitializeLibrary, &own))
		(void)dlopen(own.dli_fname, RTLD_LAZY);
	pthread_key_create(&current, thread_ends);
	gfxInitializeLibrary(NULL, 0, 0, (void *)nothing, (void *)nothing,
	    (void *)nothing, 0);
	gfxPluginConnectAll();
}

EXPORT void
gliTerminateLibrary(void)
{
}

EXPORT int
gliGetVersion(int *major, int *minor, int *build)
{
	*major = 1;
	*minor = 0;
	*build = 0;
	return 1;
}

EXPORT int
gliChoosePixelFormat(struct pixel_format **list, int *count,
    const int *attributes)
{
	(void)attributes;
	*list = NULL;
	*count = 0;
	if (!pzgl_present())
		return 1;
	*list = calloc(1, sizeof(**list));
	if (*list == NULL)
		return 1;
	(*list)->renderer = DEVICE_ID;
	(*list)->flags = PIXEL_ACCELERATED;
	*count = 1;
	return 0;
}

EXPORT int
gliDestroyPixelFormat(struct pixel_format *list)
{
	free(list);
	return 0;
}

EXPORT int
gliCreateContextWithShared(struct engine **result,
    const struct pixel_format *format, const void *group, void **table,
    void **back_table, uint32_t flags)
{
	int two = (flags & 8) != 0;
	struct engine *e = calloc(1, sizeof(*e)), *other;

	(void)format;
	*result = NULL;
	if (e == NULL)
		return 1;
	e->group = group;
	e->users = 1;
	e->offsets = offsets[two];
	pthread_mutex_lock(&lock);
	for (other = engines; other != NULL; other = other->next) {
		if (other->group == group && other->offsets == e->offsets)
			break;
	}
	e->context = pzgl_create(two ? 2 : 1,
	    other != NULL ? other->context : NULL);
	if (e->context == NULL) {
		pthread_mutex_unlock(&lock);
		free(e);
		SAY("no context");
		return 1;
	}
	e->mesa = pzgl_mesa(e->context);
	e->functions = (void **)e->mesa->Exec;
	if (!offsets_known[two]) {
		find_functions(e, offsets[two]);
		offsets_known[two] = true;
	}
	e->next = engines;
	engines = e;
	pthread_mutex_unlock(&lock);
	fill_table(e, table);
	fill_table(e, back_table);
	*result = e;
	return 0;
}

EXPORT int
gliCreateContext(void)
{
	return 1;
}

EXPORT int
gliDestroyContext(struct engine *e)
{
	struct engine **p;

	ENTER(e);
	close_views(e, NULL, NULL, true);
	enter(NULL);
	pthread_mutex_lock(&lock);
	for (p = &engines; *p != NULL && *p != e; p = &(*p)->next)
		;
	if (*p != NULL)
		*p = e->next;
	pthread_mutex_unlock(&lock);
	drop(e);
	return 0;
}

/* The current renderbuffer gets its memory from a window, or from none. */
EXPORT int
gliBindViewES(struct engine *e, struct window *window, uint32_t keep,
    GLenum format)
{
	struct gl_renderbuffer *buffer;
	struct view *v;

	(void)keep;		/* the picture always stays as it is */
	ENTER(e);
	buffer = e->mesa->CurrentRenderbuffer;
	close_views(e, buffer, window, false);
	if (window == NULL)
		return 1;
	if (buffer == NULL)
		return 0;
	v = calloc(1, sizeof(*v));
	if (v == NULL)
		return 0;
	/*
	 * Also for a program that draws in 16 bits (GL_RGB565): iOS takes
	 * surfaces of 'L565' and then doesn't show them, so the layer stays
	 * as if empty. draw_picture() converts.
	 */
	if (!window->attach(window, FORMAT_BGRA, NULL)) {
		SAY("the layer is in use or has no size");
		free(v);
		return 0;
	}
	v->window = window;
	/* Only the picture tells the size. It is for the first frame. */
	v->surface = window->begin(window);
	if (v->surface != NULL) {
		v->width = (unsigned)IOSurfaceGetWidth(v->surface);
		v->height = (unsigned)IOSurfaceGetHeight(v->surface);
		_mesa_RenderbufferStorage(GL_RENDERBUFFER, format, v->width,
		    v->height);
	}
	if (v->surface == NULL || buffer->Width != v->width ||
	    buffer->Height != v->height) {
		SAY("no renderbuffer of %u x %u", v->width, v->height);
		window->detach(window);
		free(v);
		return 0;
	}
	_mesa_reference_renderbuffer(&v->buffer, buffer);
	v->next = e->views;
	e->views = v;
	return 1;
}

EXPORT int
gliPresentViewES(struct engine *e)
{
	struct view *v;

	ENTER(e);
	for (v = e->views; v != NULL; v = v->next) {
		if (v->buffer == e->mesa->CurrentRenderbuffer)
			break;
	}
	if (v == NULL)
		return 0;
	if (v->surface == NULL)
		v->surface = v->window->begin(v->window);
	if (v->surface == NULL)
		return 0;
	if (!draw_picture(e, v)) {
		SAY("cannot draw into surface %u", IOSurfaceGetID(v->surface));
		return 0;
	}
	v->surface = NULL;
	return v->window->swap(v->window, 0) != 0;
}

/*
 * These are for notifications of transactions, for the behaviour of older
 * programs, and for textures over an IOSurface (0x38e, 0x399), which we do
 * not have.
 */
EXPORT int
gliSetInteger(struct engine *e, int name, const int *values)
{
	(void)e;
	(void)values;
	return name == 0x38e || name == 0x399;
}

#define NOT_USED(name)	EXPORT int name(void) { return 1; }
NOT_USED(gliQueryRendererInfo)
NOT_USED(gliDestroyRendererInfo)
NOT_USED(gliAttachDrawable)
NOT_USED(gliAttachDrawableWithOptions)
NOT_USED(gliSwapBuffers)
NOT_USED(gliGetInteger)
NOT_USED(gliGetAttribute)
NOT_USED(gliSetAttribute)
NOT_USED(gliCopyAttributes)
