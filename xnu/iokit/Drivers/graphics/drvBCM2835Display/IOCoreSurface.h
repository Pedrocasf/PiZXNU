/*
 * PiZXNU: pictures shared between processes and the display.
 *
 * A surface is a piece of memory with a size, a pixel format and a number.
 * Any process that knows the number can map it; the display shows it. iOS
 * calls these IOSurface / CoreSurface and reaches them through a service
 * named IOCoreSurfaceRoot. That service came with a driver Apple never
 * published: the interface here was worked out from what iOS sends.
 */
#ifndef _BCM2835_IOCORESURFACE_H
#define _BCM2835_IOCORESURFACE_H

#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOService.h>
#include <IOKit/IOBufferMemoryDescriptor.h>

#define SURFACE_MAX_PLANES	32

#define SURFACE_FORMAT_BGRA	0x42475241u	/* 'BGRA' */
#define SURFACE_FORMAT_L565	0x4c353635u	/* 'L565', little-endian 5-6-5 */
#define SURFACE_FORMAT_4444	0x34343434u	/* '4444', a r g b from the top */

/* What a surface and each of its planes publish to every process, read-only. */
struct SurfaceShared {
	uint32_t accel[2];	/* graphics chip handles; there is no chip */
	uint32_t seed;		/* changes whenever the picture was written */
	uint32_t use_count;
	uint32_t props_size;	/* a hint for the size of the property list */
};

struct SurfacePlane {
	uint32_t width, height, base, offset, bytes_per_row, size;
	uint32_t bytes_per_element, element_width, element_height;
};

class IOCoreSurface : public OSObject {
	OSDeclareDefaultStructors(IOCoreSurface)

public:
	uint32_t		id;
	uint32_t		width, height, format;
	uint32_t		bytes_per_row, bytes_per_element;
	uint32_t		element_width, element_height;
	uint32_t		offset, alloc_size;
	uint32_t		color_matrix;
	uint32_t		plane_count;
	SurfacePlane		*planes;

	IOMemoryDescriptor	*memory;
	IOBufferMemoryDescriptor *shared_memory;
	SurfaceShared		*shared;	/* [0] surface, [1 + n] plane n */
	OSDictionary		*properties;	/* under the table lock */

	/* These return a surface with one user; give it back with drop(). */
	static IOCoreSurface	*create(OSDictionary *properties);
	static IOCoreSurface	*wrap(task_t task, mach_vm_address_t address,
				    OSDictionary *properties);
	static IOCoreSurface	*lookup(uint32_t surface_id);
	void			drop(void);

	/* The pixels as the kernel sees them, or 0. */
	uint8_t			*pixels(void);

	static void		lock_table(void);
	static void		unlock_table(void);

protected:
	virtual void		free(void);

private:
	uint32_t		users;		/* under the table lock */
	IOCoreSurface		*next;
	IOMemoryMap		*kernel_map;
	uint8_t			*v3d_pixels;	/* memory of the 3D unit */
	bool			prepared;

	static IOCoreSurface	*make(task_t task, mach_vm_address_t address,
				    OSDictionary *properties);
	bool			read_geometry(void);
	bool			for_drawing(void);
	void			spread_rows(void);
	bool			read_planes(OSArray *list);
	bool			allocate(task_t task, mach_vm_address_t address);
};

class IOCoreSurfaceRoot : public IOService {
	OSDeclareDefaultStructors(IOCoreSurfaceRoot)

public:
	virtual bool		start(IOService *provider);
	virtual IOReturn	newUserClient(task_t task, void *security_id,
				    UInt32 type, IOUserClient **handler);
};

/*
 * From the 3D unit's driver: memory that the unit can draw into, or NULL. The
 * processor may cache it; the driver takes care of that around each job.
 */
extern IOMemoryDescriptor	*v3d_surface_memory(uint32_t size,
				    uint8_t **pixels);

#endif
