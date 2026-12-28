/*
 * PiZXNU: what Mesa's vc4 driver uses of libdrm. Here it leads to the 3D
 * unit's driver in our kernel (v3d_drm.c).
 */
#ifndef _XF86DRM_H_
#define _XF86DRM_H_

#include <stdint.h>
#include <stddef.h>
#include "drm-uapi/drm.h"

#ifdef __cplusplus
extern "C" {
#endif

extern int	drmIoctl(int fd, unsigned long request, void *arg);
extern int	drmGetCap(int fd, uint64_t capability, uint64_t *value);
extern int	drmPrimeFDToHandle(int fd, int prime_fd, uint32_t *handle);
extern int	drmPrimeHandleToFD(int fd, uint32_t handle, uint32_t flags,
		    int *prime_fd);
extern int	drmSyncobjCreate(int fd, uint32_t flags, uint32_t *handle);
extern int	drmSyncobjDestroy(int fd, uint32_t handle);
extern int	drmSyncobjImportSyncFile(int fd, uint32_t handle, int file);
extern int	drmSyncobjExportSyncFile(int fd, uint32_t handle, int *file);

/* Instead of mmap() on the device. */
extern void	*v3d_map(uint32_t handle);
extern void	v3d_unmap(uint32_t handle, void *address);

#ifdef __cplusplus
}
#endif
#endif
