/* PiZXNU: files that stand for a finished job. We have none (no DRM_CAP_SYNCOBJ). */
#ifndef _LIBSYNC_H_
#define _LIBSYNC_H_
static inline int sync_wait(int fd, int timeout) { (void)fd; (void)timeout; return -1; }
static inline int sync_accumulate(const char *name, int *fd1, int fd2) { (void)name; (void)fd1; (void)fd2; return -1; }
#endif
