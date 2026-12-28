/* PiZXNU: the numbers of ioctl calls, as in BSD. */
#ifndef _SYS_IOCCOM_H_
#define _SYS_IOCCOM_H_
#define _IOC(inout, group, num, len) \
	(inout | (((len) & 0x1fff) << 16) | ((group) << 8) | (num))
#define _IO(g, n)	_IOC(0x20000000u, (g), (n), 0)
#define _IOR(g, n, t)	_IOC(0x40000000u, (g), (n), sizeof(t))
#define _IOW(g, n, t)	_IOC(0x80000000u, (g), (n), sizeof(t))
#define _IOWR(g, n, t)	_IOC(0xc0000000u, (g), (n), sizeof(t))
#endif
