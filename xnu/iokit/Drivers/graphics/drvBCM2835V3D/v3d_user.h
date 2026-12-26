/*
 * PiZXNU: how a program uses the 3D unit.
 *
 * It opens the service BCM2835V3D and calls its methods with
 * IOConnectCallMethod. Memory is known by handles of its own, from 1 on;
 * IOConnectMapMemory with the handle as the type maps it, uncached. Memory
 * stays until its handle is closed and no job or mapping uses it.
 *
 * A job is described by Linux's struct drm_vc4_submit_cl (vc4_drm.h), so that
 * Mesa's driver can make it. Jobs run one after another, each with a number.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of
 * xnu.
 */
#ifndef _V3D_USER_H_
#define _V3D_USER_H_

#include "vc4_drm.h"

enum {
	/* out: the identification registers 0 to 2, bytes in all, bytes free */
	V3D_CALL_INFO		= 0,
	/* in: bytes; out: handle, bytes. The memory is zeroed. */
	V3D_CALL_CREATE		= 1,
	/* in: handle */
	V3D_CALL_CLOSE		= 2,
	/*
	 * in: address and bytes of a shader; out: handle. It is checked and
	 * copied; its memory can't be mapped or drawn into.
	 */
	V3D_CALL_CREATE_SHADER	= 3,
	/* structure in: a drm_vc4_submit_cl; out: the job's number */
	V3D_CALL_SUBMIT		= 4,
	/*
	 * in: a job's number, microseconds to wait at most.
	 * kIOReturnTimeout if it has not finished by then.
	 */
	V3D_CALL_WAIT_JOB	= 5,
	/* in: handle, microseconds: the same for all jobs that use it */
	V3D_CALL_WAIT_MEMORY	= 6,
	/*
	 * out: jobs of this program that were stopped because they hung or
	 * needed too much memory
	 */
	V3D_CALL_FAILURES	= 7,
	/*
	 * in: the number of an IOSurface; out: handle, bytes. Only for one
	 * that was made in the 3D unit's memory (IOCoreSurface.cpp).
	 */
	V3D_CALL_OPEN_SURFACE	= 8,
};

#endif /* _V3D_USER_H_ */
