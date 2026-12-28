/*
 * PiZXNU: what our programs for iOS use of its Objective-C runtime.
 * objc_msgSend must be called as the type that the method has.
 */
#ifndef _PIZXNU_OBJC_H_
#define _PIZXNU_OBJC_H_

typedef void *id;
typedef const char *SEL;
extern id	objc_getClass(const char *name);
extern SEL	sel_registerName(const char *name);
extern id	objc_msgSend(id object, SEL what, ...);
extern id	objc_allocateClassPair(id parent, const char *name, size_t extra);
extern id	object_getClass(id object);
extern void	objc_registerClassPair(id class);
extern signed char	class_addMethod(id class, SEL name, void *function,
			    const char *types);
#define PLAIN(object, name)						\
	((id (*)(id, SEL))objc_msgSend)(object, sel_registerName(name))

/* Encoding: 0x600 is ASCII. */
extern id	CFStringCreateWithCString(id allocator, const char *text,
		    unsigned encoding);

#endif
