/*
 * PiZXNU: libdrm for Mesa's vc4 driver, on top of the 3D unit's driver in our
 * kernel (v3d_user.h). The "file" is a number that nothing else looks at.
 */
#include <pzlibc.h>
#include <stdbool.h>
#include "xf86drm.h"
#include "drm-uapi/vc4_drm.h"
#include "drm-uapi/drm_fourcc.h"
#include "v3d_user.h"	/* after vc4_drm.h, whose place its own would take */

/* IOKit */
typedef unsigned int port_t;
extern const port_t	kIOMasterPortDefault;
extern port_t		mach_task_self_;
extern void		*IOServiceMatching(const char *name);
extern port_t		IOServiceGetMatchingService(port_t master, void *match);
extern int		IOServiceOpen(port_t service, port_t task,
			    uint32_t type, port_t *connection);
extern int		IOObjectRelease(port_t object);
extern int		IOConnectCallMethod(port_t connection, uint32_t selector,
			    const uint64_t *in, uint32_t in_count,
			    const void *structure, size_t structure_size,
			    uint64_t *out, uint32_t *out_count,
			    void *out_structure, size_t *out_structure_size);
extern int		IOConnectMapMemory(port_t connection, uint32_t type,
			    port_t task, uintptr_t *address, uint32_t *size,
			    uint32_t options);
extern int		IOConnectUnmapMemory(port_t connection, uint32_t type,
			    port_t task, uintptr_t address);
#define MAP_ANYWHERE	1u
#define TIMED_OUT	((int)0xE00002D6)	/* kIOReturnTimeout */
#define NO_MEMORY	((int)0xE00002BD)	/* kIOReturnNoMemory */

static port_t		connection;
static pthread_once_t	once = PTHREAD_ONCE_INIT;

static void
open_unit(void)
{
	port_t service = IOServiceGetMatchingService(kIOMasterPortDefault,
	    IOServiceMatching("BCM2835V3D"));

	if (service == 0)
		return;
	if (IOServiceOpen(service, mach_task_self_, 0, &connection) != 0)
		connection = 0;
	IOObjectRelease(service);
}

static int
call(uint32_t selector, uint64_t a, uint64_t b, uint32_t in, uint64_t *out,
    uint32_t outs)
{
	uint64_t numbers[2] = { a, b };

	return IOConnectCallMethod(connection, selector, numbers, in, NULL, 0,
	    out, outs != 0 ? &outs : NULL, NULL, NULL);
}

/* As ioctl() does: -1 and errno. */
static int
result(int error)
{
	if (error == 0)
		return 0;
	errno = error == TIMED_OUT ? ETIME : error == NO_MEMORY ? ENOMEM :
	    EINVAL;
	return -1;
}

static int
get_param(struct drm_vc4_get_param *p)
{
	uint64_t out[5];

	switch (p->param) {
	case DRM_VC4_PARAM_V3D_IDENT0:
	case DRM_VC4_PARAM_V3D_IDENT1:
	case DRM_VC4_PARAM_V3D_IDENT2:
		if (call(V3D_CALL_INFO, 0, 0, 0, out, 5) != 0)
			return result(-1);
		p->value = out[p->param - DRM_VC4_PARAM_V3D_IDENT0];
		return 0;
	case DRM_VC4_PARAM_SUPPORTS_BRANCHES:
	case DRM_VC4_PARAM_SUPPORTS_ETC1:
	case DRM_VC4_PARAM_SUPPORTS_THREADED_FS:
	case DRM_VC4_PARAM_SUPPORTS_FIXED_RCL_ORDER:
		p->value = 1;
		return 0;
	}
	return result(-1);
}

int
drmIoctl(int fd, unsigned long request, void *arg)
{
	uint64_t out[2];
	int error;

	(void)fd;
	pthread_once(&once, open_unit);
	if (connection == 0) {
		errno = ENODEV;
		return -1;
	}
	switch (request) {
	case DRM_IOCTL_VC4_GET_PARAM:
		return get_param(arg);
	case DRM_IOCTL_VC4_CREATE_BO: {
		struct drm_vc4_create_bo *c = arg;

		error = call(V3D_CALL_CREATE, c->size, 0, 1, out, 2);
		if (error == 0)
			c->handle = (uint32_t)out[0];
		return result(error);
	}
	case DRM_IOCTL_VC4_CREATE_SHADER_BO: {
		struct drm_vc4_create_shader_bo *c = arg;

		error = call(V3D_CALL_CREATE_SHADER, c->data, c->size, 2, out, 1);
		if (error == 0)
			c->handle = (uint32_t)out[0];
		return result(error);
	}
	case DRM_IOCTL_GEM_CLOSE:
		return result(call(V3D_CALL_CLOSE,
		    ((struct drm_gem_close *)arg)->handle, 0, 1, NULL, 0));
	case DRM_IOCTL_GEM_OPEN: {
		struct drm_gem_open *o = arg;	/* the name is an IOSurface's */

		error = call(V3D_CALL_OPEN_SURFACE, o->name, 0, 1, out, 2);
		if (error == 0) {
			o->handle = (uint32_t)out[0];
			o->size = out[1];
		}
		return result(error);
	}
	case DRM_IOCTL_VC4_SUBMIT_CL: {
		struct drm_vc4_submit_cl *s = arg;
		uint32_t outs = 1;

		error = IOConnectCallMethod(connection, V3D_CALL_SUBMIT, NULL,
		    0, s, sizeof(*s), out, &outs, NULL, NULL);
		if (error == 0)
			s->seqno = out[0];
		return result(error);
	}
	case DRM_IOCTL_VC4_WAIT_SEQNO: {
		struct drm_vc4_wait_seqno *w = arg;

		return result(call(V3D_CALL_WAIT_JOB, w->seqno,
		    w->timeout_ns / 1000, 2, NULL, 0));
	}
	case DRM_IOCTL_VC4_WAIT_BO: {
		struct drm_vc4_wait_bo *w = arg;

		return result(call(V3D_CALL_WAIT_MEMORY, w->handle,
		    w->timeout_ns / 1000, 2, NULL, 0));
	}
	case DRM_IOCTL_VC4_MMAP_BO:		/* v3d_map does it */
	case DRM_IOCTL_VC4_SET_TILING:		/* no other program needs it */
	case DRM_IOCTL_VC4_LABEL_BO:
		return 0;
	}
	return result(-1);
}

void *
v3d_map(uint32_t handle)
{
	uintptr_t address = 0;
	uint32_t size = 0;

	if (IOConnectMapMemory(connection, handle, mach_task_self_, &address,
	    &size, MAP_ANYWHERE) != 0)
		return MAP_FAILED;
	return (void *)address;
}

void
v3d_unmap(uint32_t handle, void *address)
{
	(void)IOConnectUnmapMemory(connection, handle, mach_task_self_,
	    (uintptr_t)address);
}

/* What our kernel does not have. */
int
drmGetCap(int fd, uint64_t capability, uint64_t *value)
{
	(void)fd;
	(void)capability;
	*value = 0;
	return 0;
}

int
drmPrimeFDToHandle(int fd, int prime_fd, uint32_t *handle)
{
	(void)fd; (void)prime_fd; (void)handle;
	return -1;
}

int
drmPrimeHandleToFD(int fd, uint32_t handle, uint32_t flags, int *prime_fd)
{
	(void)fd; (void)handle; (void)flags; (void)prime_fd;
	return -1;
}

int
drmSyncobjCreate(int fd, uint32_t flags, uint32_t *handle)
{
	(void)fd; (void)flags; (void)handle;
	return -1;
}

int
drmSyncobjDestroy(int fd, uint32_t handle)
{
	(void)fd; (void)handle;
	return -1;
}

int
drmSyncobjImportSyncFile(int fd, uint32_t handle, int file)
{
	(void)fd; (void)handle; (void)file;
	return -1;
}

int
drmSyncobjExportSyncFile(int fd, uint32_t handle, int *file)
{
	(void)fd; (void)handle; (void)file;
	return -1;
}
