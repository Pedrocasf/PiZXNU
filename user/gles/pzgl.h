/*
 * PiZXNU: OpenGL ES for our own use: contexts of Mesa's state tracker on the
 * Pi's 3D unit. A context has no window: programs draw into framebuffer
 * objects, as they do on iOS.
 */
#ifndef _PZGL_H_
#define _PZGL_H_

#include <stdbool.h>

struct pzgl;

/* OpenGL ES 1 or 2; objects shared with another context, or NULL. */
extern struct pzgl	*pzgl_create(int version, struct pzgl *share);
extern void		pzgl_destroy(struct pzgl *context);
/* Whether there is a 3D unit. */
extern bool		pzgl_present(void);
/* Mesa's own structure of a context. */
extern struct gl_context	*pzgl_mesa(struct pzgl *context);
/* For this thread; NULL for none. */
extern bool		pzgl_use(struct pzgl *context);

#endif
