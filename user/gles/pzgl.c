/* PiZXNU: see pzgl.h. */
#include <stdlib.h>
#include <pthread.h>
#include "pipe/p_context.h"
#include "pipe/p_screen.h"
#include "frontend/api.h"
#include "state_tracker/st_gl_api.h"
#include "vc4/vc4_screen.h"
#include "state_tracker/st_context.h"
#include "pzgl.h"

struct pzgl {
	struct st_context_iface	*st;
};

static struct st_api		*api;
static struct st_manager	manager;
static pthread_once_t		once = PTHREAD_ONCE_INIT;

static int
get_param(struct st_manager *m, enum st_manager_param param)
{
	(void)m;
	(void)param;
	return 0;
}

static void
start(void)
{
	manager.get_param = get_param;
	/* The number stands for a file that v3d_drm.c does not need. */
	manager.screen = vc4_screen_create(1000, NULL);
	if (manager.screen != NULL)
		api = st_gl_api_create();
}

struct pzgl *
pzgl_create(int version, struct pzgl *share)
{
	struct st_context_attribs attribs = { 0 };
	enum st_context_error error;
	struct pzgl *context;

	pthread_once(&once, start);
	if (api == NULL)
		return NULL;
	context = calloc(1, sizeof(*context));
	if (context == NULL)
		return NULL;
	attribs.profile = version == 1 ? ST_PROFILE_OPENGL_ES1 :
	    ST_PROFILE_OPENGL_ES2;
	attribs.major = version;
	attribs.visual.no_config = true;
	context->st = api->create_context(api, &manager, &attribs, &error,
	    share != NULL ? share->st : NULL);
	if (context->st == NULL) {
		free(context);
		return NULL;
	}
	return context;
}

bool
pzgl_present(void)
{
	pthread_once(&once, start);
	return api != NULL;
}

struct gl_context *
pzgl_mesa(struct pzgl *context)
{
	return ((struct st_context *)context->st)->ctx;
}

bool
pzgl_use(struct pzgl *context)
{
	return api != NULL && api->make_current(api,
	    context != NULL ? context->st : NULL, NULL, NULL);
}

void
pzgl_destroy(struct pzgl *context)
{
	if (context == NULL)
		return;
	context->st->destroy(context->st);
	free(context);
}
