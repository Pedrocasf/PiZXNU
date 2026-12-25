/*
 * Builds the flattened device tree in Apple's format (pexpert/device_tree.h),
 * as iBoot does, describing the BCM2835:
 *
 *   node     = { uint32 nProperties; uint32 nChildren; property[]; node children[] }
 *   property = { char name[32]; uint32 length; value padded to 4 bytes }
 */
#include "piboot.h"

#define MAX_NODES	24
#define MAX_PROPS	12
#define MAX_KIDS	12

struct prop {
	const char *name;
	const void *value;
	uint32_t len;
	uint32_t words[4];	/* storage for small integer properties */
};

struct node {
	struct prop props[MAX_PROPS];
	uint32_t nprops;
	struct node *kids[MAX_KIDS];
	uint32_t nkids;
};

static struct node pool[MAX_NODES];
static uint32_t npool;

static struct node *node_new(struct node *parent, const char *name)
{
	if (npool == MAX_NODES)
		panic("devtree: out of nodes");
	struct node *n = &pool[npool++];
	memset(n, 0, sizeof(*n));
	if (parent) {
		if (parent->nkids == MAX_KIDS)
			panic("devtree: too many children");
		parent->kids[parent->nkids++] = n;
	}
	struct prop *p = &n->props[n->nprops++];
	p->name = "name";
	p->value = name;
	p->len = strlen(name) + 1;
	return n;
}

static struct prop *prop_add(struct node *n, const char *name)
{
	if (n->nprops == MAX_PROPS)
		panic("devtree: too many properties");
	struct prop *p = &n->props[n->nprops++];
	p->name = name;
	return p;
}

static void prop_str(struct node *n, const char *name, const char *s)
{
	struct prop *p = prop_add(n, name);
	p->value = s;
	p->len = strlen(s) + 1;
}

/* For lists of NUL-separated strings, such as "compatible"; len includes all NULs. */
static void prop_bytes(struct node *n, const char *name, const void *v, uint32_t len)
{
	struct prop *p = prop_add(n, name);
	p->value = v;
	p->len = len;
}

static void prop_u32(struct node *n, const char *name, uint32_t a)
{
	struct prop *p = prop_add(n, name);
	p->words[0] = a;
	p->value = p->words;
	p->len = 4;
}

/* A device-tree boolean: the property exists with no value. */
static void prop_empty(struct node *n, const char *name)
{
	struct prop *p = prop_add(n, name);
	p->value = NULL;
	p->len = 0;
}

static void prop_u32x2(struct node *n, const char *name, uint32_t a, uint32_t b)
{
	struct prop *p = prop_add(n, name);
	p->words[0] = a;
	p->words[1] = b;
	p->value = p->words;
	p->len = 8;
}

static uint8_t *out_ptr, *out_end;

static void emit(const void *v, uint32_t len)
{
	if (out_ptr + ((len + 3) & ~3u) > out_end)
		panic("devtree: buffer too small");
	memcpy(out_ptr, v, len);
	memset(out_ptr + len, 0, ((len + 3) & ~3u) - len);
	out_ptr += (len + 3) & ~3u;
}

static void serialize(const struct node *n)
{
	uint32_t hdr[2] = { n->nprops, n->nkids };
	emit(hdr, sizeof(hdr));
	for (uint32_t i = 0; i < n->nprops; i++) {
		char name[32];
		memset(name, 0, sizeof(name));
		strlcpy_(name, n->props[i].name, sizeof(name));
		emit(name, sizeof(name));
		emit(&n->props[i].len, 4);
		if (n->props[i].len)
			emit(n->props[i].value, n->props[i].len);
	}
	for (uint32_t i = 0; i < n->nkids; i++)
		serialize(n->kids[i]);
}

#define BCM2835_IRQ_PHANDLE	1

static struct node *io_device(struct node *armio, const char *name, const char *compat,
			      uint32_t phys, uint32_t size, int irq)
{
	struct node *n = node_new(armio, name);
	prop_str(n, "compatible", compat);
	prop_str(n, "device_type", name);
	/* reg is relative to arm-io's base, as on Apple's SoCs. */
	prop_u32x2(n, "reg", phys - BCM2835_PERIPH_BASE, size);
	if (irq >= 0) {
		prop_u32(n, "interrupts", (uint32_t)irq);
		/* iokit finds the controller through this phandle. */
		prop_u32(n, "interrupt-parent", BCM2835_IRQ_PHANDLE);
	}
	return n;
}

static const char root_compat[] = "RaspberryPi,Zero\0BCM2835\0";

/*
 * iOS picks its settings by device, and a system image only has those of the
 * device it was made for. The boot argument "iosdev=<board>,<model>", such as
 * iosdev=N72AP,iPod2,1, puts that name first; ours still follow for drivers.
 */
static void root_identity(struct node *root, const char *cmd)
{
	static char compat[32 + sizeof(root_compat)], model[32];
	const char *key = "iosdev=", *p = cmd;
	uint32_t board = 0, m = 0;

	for (; p && *p; p++) {
		uint32_t i = 0;
		if (p != cmd && p[-1] != ' ')
			continue;
		while (key[i] && p[i] == key[i])
			i++;
		if (key[i] == 0) {
			p += i;
			while (*p && *p != ',' && *p != ' ' && board < 31)
				compat[board++] = *p++;
			if (*p == ',')
				p++;
			while (*p && *p != ' ' && m < sizeof(model) - 1)
				model[m++] = *p++;
			break;
		}
	}
	if (board && m) {
		compat[board++] = 0;
		model[m] = 0;
	} else {
		board = 0;
		strlcpy_(model, "Raspberry Pi Zero", sizeof(model));
	}
	memcpy(compat + board, root_compat, sizeof(root_compat));
	prop_bytes(root, "compatible", compat, board + sizeof(root_compat));
	prop_str(root, "model", model);
}

uint32_t devtree_build(void *buf, uint32_t buflen, uint32_t mem_base, uint32_t mem_size,
		       uint32_t board_rev, uint32_t ramdisk_phys,
		       uint32_t ramdisk_size, const char *log, uint32_t log_len,
		       const char *cmd)
{
	npool = 0;

	struct node *root = node_new(0, "device-tree");
	root_identity(root, cmd);
	prop_u32(root, "board-revision", board_rev);
	prop_u32(root, "#address-cells", 1);
	prop_u32(root, "#size-cells", 1);

	struct node *chosen = node_new(root, "chosen");
	prop_str(chosen, "firmware-version", "PiBoot-1");
	prop_u32(chosen, "debug-enabled", 1);
	/* PiBoot's console output so far, so the kernel can replay it on the USB console. */
	prop_bytes(chosen, "piboot-log", log, log_len);
	if (ramdisk_size) {
		struct node *map = node_new(chosen, "memory-map");
		/* xnu's IOFindBSDRoot() turns this into a md(4) device. */
		prop_u32x2(map, "RAMDisk", ramdisk_phys, ramdisk_size);
	}

	struct node *cpus = node_new(root, "cpus");
	struct node *cpu0 = node_new(cpus, "cpu0");
	prop_str(cpu0, "compatible", "ARM,1176JZF-S");
	prop_str(cpu0, "device_type", "cpu");
	prop_str(cpu0, "state", "running");
	prop_u32(cpu0, "reg", 0);
	prop_u32(cpu0, "timebase-frequency", BCM2835_SYSTIMER_HZ);
	prop_u32(cpu0, "clock-frequency", 700000000u);

	struct node *memory = node_new(root, "memory");
	prop_str(memory, "device_type", "memory");
	prop_u32x2(memory, "reg", mem_base, mem_size);

	struct node *armio = node_new(root, "arm-io");
	prop_str(armio, "compatible", "arm-io,bcm2835");
	prop_str(armio, "device_type", "soc");
	/*
	 * The arm-io children have one address cell and one size cell, and
	 * their reg addresses are offsets from the peripheral base.  The
	 * ranges property maps that child address space onto the parent's
	 * physical address space: child 0 -> 0x20000000, 16 MiB.
	 */
	prop_u32(armio, "#address-cells", 1);
	prop_u32(armio, "#size-cells", 1);
	{
		static const uint32_t armio_ranges[3] = {
			0, BCM2835_PERIPH_BASE, BCM2835_PERIPH_SIZE
		};
		prop_bytes(armio, "ranges", armio_ranges, sizeof(armio_ranges));
	}

	/* Interrupt numbers: 0-63 are the GPU's IRQs, 64 + n is ARM basic IRQ n. */
	struct node *ic = io_device(armio, "interrupt-controller", "bcm2835,armctrl-ic",
	    BCM2835_IRQ_BASE, 0x200, -1);
	prop_empty(ic, "interrupt-controller");
	prop_u32(ic, "#interrupt-cells", 1);
	prop_u32(ic, "AAPL,phandle", BCM2835_IRQ_PHANDLE);
	/* System timer channels 1 and 3 belong to the ARM: IRQs 1 and 3. */
	io_device(armio, "timer", "bcm2835,system-timer", BCM2835_SYSTIMER_BASE, 0x1000, 1);
	io_device(armio, "uart0", "arm,pl011", BCM2835_UART0_BASE, 0x1000, 57);
	io_device(armio, "gpio", "bcm2835,gpio", BCM2835_GPIO_BASE, 0x1000, 49);
	io_device(armio, "mailbox", "bcm2835,mbox", BCM2835_MBOX_BASE, 0x40, 65);
	io_device(armio, "sdhci", "bcm2835,emmc", BCM2835_EMMC_BASE, 0x100, 62);
	io_device(armio, "display", "bcm2835,hvs", BCM2835_HVS_BASE, 0x6000, -1);
	io_device(armio, "usb-otg", "synopsys,dwc-otg", BCM2835_USB_BASE, 0x10000, 9);

	out_ptr = buf;
	out_end = (uint8_t *)buf + buflen;
	serialize(root);
	return (uint32_t)(out_ptr - (uint8_t *)buf);
}
