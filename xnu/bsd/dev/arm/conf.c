/*
 * Copyright (c) 2000 Apple Computer, Inc. All rights reserved.
 *
 * @APPLE_OSREFERENCE_LICENSE_HEADER_START@
 * 
 * This file contains Original Code and/or Modifications of Original Code
 * as defined in and that are subject to the Apple Public Source License
 * Version 2.0 (the 'License'). You may not use this file except in
 * compliance with the License. The rights granted to you under the License
 * may not be used to create, or enable the creation or redistribution of,
 * unlawful or unlicensed copies of an Apple operating system, or to
 * circumvent, violate, or enable the circumvention or violation of, any
 * terms of an Apple operating system software license agreement.
 * 
 * Please obtain a copy of the License at
 * http://www.opensource.apple.com/apsl/ and read it before using this file.
 * 
 * The Original Code and all software distributed under the License are
 * distributed on an 'AS IS' basis, WITHOUT WARRANTY OF ANY KIND, EITHER
 * EXPRESS OR IMPLIED, AND APPLE HEREBY DISCLAIMS ALL SUCH WARRANTIES,
 * INCLUDING WITHOUT LIMITATION, ANY WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE, QUIET ENJOYMENT OR NON-INFRINGEMENT.
 * Please see the License for the specific language governing rights and
 * limitations under the License.
 * 
 * @APPLE_OSREFERENCE_LICENSE_HEADER_END@
 */
/*
 * PiZXNU: BSD device switch tables for the ARM port.
 *
 * Only the console (major 0) and the keyboard/monitor tty (major 12) exist
 * so far. Blocks 8-15 of bdevsw are where the SD/MMC block driver will go
 * (phase 6). Everything else is NO_CDEVICE/NO_BDEVICE.
 */

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/conf.h>
#include <sys/tty.h>
#include <sys/vnode.h>
#include <machine/cons.h>

int chrtoblk(dev_t dev);
int chrtoblk_set(int cdev, int bdev);
int iskmemdev(dev_t dev);
int isdisk(dev_t dev, int type);

struct bdevsw bdevsw[] = {
	NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE,	/* 0-7 */
	NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE,	/* 8-15 */
	NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE,	/* 16-23 */
	NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE,	/* 24-31 */
	NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE,	/* 32-39 */
	NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE,	/* 40-47 */
	NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE,	/* 48-55 */
	NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE, NO_BDEVICE,	/* 56-63 */
};

int nblkdev = sizeof(bdevsw) / sizeof(bdevsw[0]);

extern struct tty *km_tty[];

struct cdevsw cdevsw[] = {
	{	/* 0: console */
		consopen, consclose, consread, conswrite,
		consioctl, (stop_fcn_t *)&nulldev,
		(reset_fcn_t *)&nulldev, 0, consselect,
		eno_mmap, eno_strat, eno_getc, eno_putc, D_TTY
	},
	NO_CDEVICE, NO_CDEVICE, NO_CDEVICE, NO_CDEVICE,
	NO_CDEVICE, NO_CDEVICE, NO_CDEVICE, NO_CDEVICE,
	NO_CDEVICE, NO_CDEVICE, NO_CDEVICE,
	{	/* 12: km */
		kmopen, kmclose, kmread, kmwrite,
		kmioctl, (stop_fcn_t *)&nulldev,
		(reset_fcn_t *)&nulldev, km_tty, ttselect,
		eno_mmap, eno_strat, eno_getc, eno_putc, 0
	},
	NO_CDEVICE, NO_CDEVICE, NO_CDEVICE, NO_CDEVICE,	/* 13-16 */
	NO_CDEVICE, NO_CDEVICE, NO_CDEVICE, NO_CDEVICE,	/* 17-20 */
	NO_CDEVICE, NO_CDEVICE, NO_CDEVICE, NO_CDEVICE,	/* 21-24 */
	NO_CDEVICE, NO_CDEVICE, NO_CDEVICE, NO_CDEVICE,	/* 25-28 */
	NO_CDEVICE, NO_CDEVICE, NO_CDEVICE, NO_CDEVICE,	/* 29-32 */
	NO_CDEVICE, NO_CDEVICE, NO_CDEVICE, NO_CDEVICE,	/* 33-36 */
	NO_CDEVICE, NO_CDEVICE, NO_CDEVICE, NO_CDEVICE,	/* 37-40 */
	NO_CDEVICE, NO_CDEVICE, NO_CDEVICE, NO_CDEVICE,	/* 41-44 */
	NO_CDEVICE, NO_CDEVICE, NO_CDEVICE, NO_CDEVICE,	/* 45-48 */
	NO_CDEVICE, NO_CDEVICE, NO_CDEVICE, NO_CDEVICE,	/* 49-52 */
	NO_CDEVICE, NO_CDEVICE, NO_CDEVICE, NO_CDEVICE,	/* 53-56 */
	NO_CDEVICE, NO_CDEVICE, NO_CDEVICE, NO_CDEVICE,	/* 57-60 */
	NO_CDEVICE, NO_CDEVICE, NO_CDEVICE,	/* 61-63 */
};

int nchrdev = sizeof(cdevsw) / sizeof(cdevsw[0]);

static int chrtoblktab[] = {
	NODEV, NODEV, NODEV, NODEV, NODEV, NODEV, NODEV, NODEV,	/* 0-7 */
	NODEV, NODEV, NODEV, NODEV, NODEV, NODEV, NODEV, NODEV,	/* 8-15 */
	NODEV, NODEV, NODEV, NODEV, NODEV, NODEV, NODEV, NODEV,	/* 16-23 */
	NODEV, NODEV, NODEV, NODEV, NODEV, NODEV, NODEV, NODEV,	/* 24-31 */
	NODEV, NODEV, NODEV, NODEV, NODEV, NODEV, NODEV, NODEV,	/* 32-39 */
	NODEV, NODEV, NODEV, NODEV, NODEV, NODEV, NODEV, NODEV,	/* 40-47 */
	NODEV, NODEV, NODEV, NODEV, NODEV, NODEV, NODEV, NODEV,	/* 48-55 */
	NODEV, NODEV, NODEV, NODEV, NODEV, NODEV, NODEV, NODEV,	/* 56-63 */
};

dev_t
chrtoblk(dev_t dev)
{
	int blkmaj;

	if (major(dev) >= nchrdev)
		return NODEV;
	blkmaj = chrtoblktab[major(dev)];
	if (blkmaj == NODEV)
		return NODEV;
	return makedev(blkmaj, minor(dev));
}

int
chrtoblk_set(int cdev, int bdev)
{
	if (cdev >= nchrdev)
		return NODEV;
	if (bdev != NODEV && bdev >= nblkdev)
		return NODEV;
	chrtoblktab[cdev] = bdev;
	return 0;
}

int
isdisk(dev_t dev, int type)
{
	dev_t maj = major(dev);

	switch (type) {
	case VCHR:
		maj = chrtoblk(maj);
		if (maj == NODEV)
			break;
		/* FALLTHROUGH */
	case VBLK:
		if (bdevsw[maj].d_type == D_DISK)
			return 1;
		break;
	}
	return 0;
}

int
iskmemdev(dev_t dev)
{
	(void)dev;
	return 0;
}
