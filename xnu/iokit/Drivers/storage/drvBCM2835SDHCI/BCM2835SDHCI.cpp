/*
 * PiZXNU: Broadcom BCM2835 EMMC/SDHCI host controller and SD card.
 *
 * The controller is the Arasan SDHCI block at 0x20300000.  This driver
 * initialises it, identifies the SD card with the standard SD command
 * sequence, and exposes the card as a BSD disk (disk0) plus a minimal
 * IOMedia service so IOFindBSDRoot() can select it as the root device.
 *
 * Only PIO transfers are used.  The card is addressed in 512-byte units,
 * which is what the kernel's HFS+ implementation wants.  The driver does
 * not implement a partition scheme yet; a raw HFS+ volume on the card is
 * exposed as the whole disk.
 *
 * The controller has two BCM2835-specific restrictions:
 *  - registers must be accessed as aligned 32-bit words;
 *  - successive writes to registers (except the data port) must be at
 *    least two SD clocks apart.
 * Both are handled by the accessors below.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of
 * xnu.
 */

#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOBSD.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <libkern/libkern.h>

#include <pexpert/arm/bcm2835.h>

#include <sys/param.h>
#include <sys/types.h>
#include <sys/buf.h>
#include <sys/conf.h>
#include <sys/disk.h>
#include <sys/errno.h>
#include <sys/fcntl.h>
#include <sys/proc.h>
#include <sys/systm.h>
#include <miscfs/devfs/devfs.h>

#include <vm/pmap.h>

extern "C" ppnum_t pmap_find_phys(pmap_t pmap, addr64_t va);
extern "C" void arm_dcache_clean_range(uint32_t va, uint32_t len);
extern "C" void arm_dcache_inval_range(uint32_t va, uint32_t len);
extern "C" uint32_t pe_arm_now_us(void);
extern "C" void pe_arm_delay_us(uint32_t us);
extern "C" int devfs_is_ready(void);

/* BCM2835 system timer (USB serial console uses the same microsecond clock). */
#define SDHCI_IO_VIRT			(0xF0000000u)	/* start.s early I/O window */
#define SDHCI_EMMC_VIRT			(SDHCI_IO_VIRT + (BCM2835_EMMC_BASE - BCM2835_PERIPH_BASE))
#define SDHCI_MBOX_VIRT			(SDHCI_IO_VIRT + (BCM2835_MBOX_BASE - BCM2835_PERIPH_BASE))

/* SDHCI register offsets. */
#define SDHCI_DMA_ADDRESS		0x00
#define SDHCI_BLOCK_SIZE		0x04
#define SDHCI_BLOCK_COUNT		0x06
#define SDHCI_ARGUMENT			0x08
#define SDHCI_TRANSFER_MODE		0x0C
#define SDHCI_COMMAND			0x0E
#define SDHCI_RESPONSE0			0x10
#define SDHCI_RESPONSE1			0x14
#define SDHCI_RESPONSE2			0x18
#define SDHCI_RESPONSE3			0x1C
#define SDHCI_BUFFER_DATA		0x20
#define SDHCI_PRESENT_STATE		0x24
#define SDHCI_HOST_CONTROL		0x28
#define SDHCI_POWER_CONTROL		0x29
#define SDHCI_BLOCK_GAP_CONTROL		0x2A
#define SDHCI_WAKEUP_CONTROL		0x2B
#define SDHCI_CLOCK_CONTROL		0x2C
#define SDHCI_TIMEOUT_CONTROL		0x2E
#define SDHCI_SOFTWARE_RESET		0x2F
#define SDHCI_INT_STATUS		0x30
#define SDHCI_INT_STATUS_ENABLE		0x34
#define SDHCI_INT_SIGNAL_ENABLE		0x38
#define SDHCI_AUTO_CMD12_ERR_STATUS	0x3C
#define SDHCI_HOST_CONTROL2		0x3E
#define SDHCI_CAPABILITIES		0x40
#define SDHCI_CAPABILITIES1		0x44
#define SDHCI_HOST_VERSION		0xFE

/* Command register. */
#define SDHCI_CMD_RESP_NONE		0x00
#define SDHCI_CMD_RESP_LONG		0x01
#define SDHCI_CMD_RESP_SHORT		0x02
#define SDHCI_CMD_RESP_BUSY		0x03
#define SDHCI_CMD_CRC			0x08
#define SDHCI_CMD_INDEX			0x10
#define SDHCI_CMD_DATA			0x20

/* Transfer mode register. */
#define SDHCI_TRNS_BLK_CNT_EN		0x0002
#define SDHCI_TRNS_ACMD12		0x0004
#define SDHCI_TRNS_READ			0x0010
#define SDHCI_TRNS_MULTI		0x0020

/* Present state. */
#define SDHCI_PRES_CMD_INHIBIT		0x00000001
#define SDHCI_PRES_DATA_INHIBIT		0x00000002
#define SDHCI_PRES_CARD_PRESENT		0x00010000

/* Clock control. */
#define SDHCI_CLOCK_INT_EN		0x0001
#define SDHCI_CLOCK_INT_STABLE		0x0002
#define SDHCI_CLOCK_SD_EN		0x0004

/* Software reset. */
#define SDHCI_RESET_ALL			0x01
#define SDHCI_RESET_CMD			0x02
#define SDHCI_RESET_DATA		0x04

/* Interrupt status bits. */
#define SDHCI_INT_CMD_COMPLETE		0x0001
#define SDHCI_INT_XFER_COMPLETE		0x0002
#define SDHCI_INT_BUF_WR_READY		0x0010
#define SDHCI_INT_BUF_RD_READY		0x0020
#define SDHCI_INT_ERROR			0x8000

#define SDHCI_ERROR_ENABLE_ALL		0xFFFF
#define SDHCI_STATUS_NORMAL_ENABLE	(SDHCI_INT_CMD_COMPLETE | \
					 SDHCI_INT_XFER_COMPLETE | \
					 SDHCI_INT_BUF_WR_READY | \
					 SDHCI_INT_BUF_RD_READY)

/* SD commands used during identification and block I/O. */
#define SD_CMD_GO_IDLE_STATE		0
#define SD_CMD_ALL_SEND_CID		2
#define SD_CMD_SEND_RELATIVE_ADDR	3
#define SD_CMD_SELECT_CARD		7
#define SD_CMD_SEND_IF_COND		8
#define SD_CMD_SEND_CSD			9
#define SD_CMD_STOP_TRANSMISSION	12
#define SD_CMD_SET_BLOCKLEN		16
#define SD_CMD_READ_SINGLE_BLOCK	17
#define SD_CMD_READ_MULTIPLE_BLOCK	18
#define SD_CMD_WRITE_SINGLE_BLOCK	24
#define SD_CMD_WRITE_MULTIPLE_BLOCK	25
#define SD_CMD_APP_CMD			55
#define SD_ACMD_SEND_OP_COND		41

/* R1 card status error bits we treat as fatal for normal I/O. */
#define SD_R1_ERRORS			0xE4DE0000u

/* Blocking unit and per-command limit. */
#define SD_SECTOR_SIZE			512
#define SD_MAX_TRANSFER_BLOCKS		128

/* Primary MBR partition table. */
#define MBR_SIGNATURE_OFFSET		510
#define MBR_PARTITION_TABLE_OFFSET	446
#define MBR_PARTITION_ENTRY_SIZE	16
#define MBR_PARTITION_COUNT		4
#define MBR_TYPE_EXTENDED		0x05
#define MBR_TYPE_EXTENDED_LBA		0x0F
#define MBR_TYPE_LINUX_EXTENDED		0x85
#define MBR_TYPE_GPT_PROTECTIVE		0xEE

/* Property mailbox. */
#define MBOX_READ			0x00
#define MBOX_STATUS			0x18
#define MBOX_WRITE			0x20
#define MBOX1_STATUS			0x38
#define MBOX_FULL			0x80000000u
#define MBOX_EMPTY			0x40000000u
#define MBOX_PROP_CHANNEL		8
#define MBOX_GPU_BUS_OFFSET		0x40000000u

#define MBOX_TAG_SET_POWER_STATE	0x00028001u
#define MBOX_TAG_GET_CLOCK_RATE		0x00030002u
#define MBOX_POWER_DEVICE_SDHCI		0
#define MBOX_POWER_STATE_ON		0x3	/* ON | WAIT */
#define MBOX_CLOCK_ID_EMMC		1

/*
 * The IOStorageFamily is not part of the public xnu source.  IOFindBSDRoot()
 * and IOBSDNameMatching() only need a service whose class chain contains
 * IOMedia and which carries BSD Name/Major/Minor, Content, Whole/Leaf, Size
 * and Preferred Block Size properties.  The actual block I/O goes through
 * the BSD bdevsw entry, not through this object.
 */
class IOMedia : public IOService {
	OSDeclareDefaultStructors(IOMedia);

public:
	virtual bool matchPropertyTable(OSDictionary *table, SInt32 *score);
};

OSDefineMetaClassAndStructors(IOMedia, IOService);

bool
IOMedia::matchPropertyTable(OSDictionary *table, SInt32 *score)
{
	(void)score;

	if (!compareProperty(table, "Content"))
		return false;
	if (!compareProperty(table, "Whole"))
		return false;
	if (!compareProperty(table, "Leaf"))
		return false;

	return true;
}

struct BCM2835MBRPartition {
	bool valid;
	bool hfs;
	uint8_t type;
	uint64_t base_sector;
	uint64_t sector_count;
	uint32_t sector_size;
	IOMedia *media;
};

#define super IOService

class BCM2835SDHCI : public IOService {
	OSDeclareDefaultStructors(BCM2835SDHCI);

public:
	virtual bool start(IOService *provider);
	virtual void stop(IOService *provider);
	virtual void free(void);

	int readBlocks(uint64_t sector, uint32_t count, void *data);
	int writeBlocks(uint64_t sector, uint32_t count, const void *data);

	bool getRegion(uint32_t minor, uint64_t *base_sector,
		       uint64_t *sector_count, uint32_t *sector_size) const;
	bool setRegionSectorSize(uint32_t minor, uint32_t size);
	bool isWritable(void) const { return writable; }
	void registerDevfsNode(void);

private:
	uint32_t regRead32(uint32_t off);
	uint16_t regRead16(uint32_t off);
	uint8_t regRead8(uint32_t off);
	void regWrite32(uint32_t off, uint32_t val);
	void regWrite16(uint32_t off, uint16_t val);
	void regWrite8(uint32_t off, uint8_t val);
	uint32_t fifoRead(void);
	void fifoWrite(uint32_t val);

	uint32_t nowUs(void);
	void delayUs(uint32_t us);
	bool waitInhibit(uint32_t timeout_us);
	int waitStatus(uint32_t want, uint32_t timeout_us, uint32_t *status);
	void resetCmdData(void);

	bool mboxCall(uint32_t tag, uint32_t val_len, uint32_t data0,
		      uint32_t data1);
	bool mboxPowerOn(void);
	uint32_t mboxGetClockRate(void);

	bool controllerInit(void);
	bool setClock(uint32_t target_hz);
	bool cardInit(void);
	bool mbrDetect(void);
	bool hfsDetect(void);
	bool registerBlockDevice(void);
	bool createMedia(void);

	int command(uint8_t index, uint32_t arg, uint8_t resp_type, bool crc,
		    bool index_check, bool data, bool read, uint32_t blocks,
		    uint32_t *resp);
	int transferData(bool read, uint32_t blocks, void *data);
	int readSectorsLocked(uint64_t sector, uint32_t count, void *data);
	int writeSectorsLocked(uint64_t sector, uint32_t count,
			       const void *data);
	void releaseMedia(void);
	void cleanup(void);

	IOLock *lock;
	IOMedia *media;
	uint32_t emmc_clock_hz;
	uint32_t whole_sector_size;
	uint32_t partition_count;
	uint32_t rca;
	uint32_t last_write_us;
	uint64_t total_bytes;
	bool card_present;
	bool high_capacity;
	bool writable;
	bool hfs;
	BCM2835MBRPartition partitions[MBR_PARTITION_COUNT];
	void *devfs_nodes[MBR_PARTITION_COUNT + 1];
	uint32_t bounce[SD_SECTOR_SIZE / 4];
	uint8_t sector_buf[SD_SECTOR_SIZE];
};

OSDefineMetaClassAndStructors(BCM2835SDHCI, IOService);

/* A single EMMC controller/card on this board. */
static BCM2835SDHCI *gSDHCI;
static volatile bool gDriverStarted;
static int gBDevMajor = -1;

static int sdopen(dev_t dev, int flags, int devtype, struct proc *p);
static int sdclose(dev_t dev, int flags, int devtype, struct proc *p);
static void sdstrategy(struct buf *bp);
static int sdioctl(dev_t dev, u_long cmd, caddr_t data, int flag,
	struct proc *p);
static int sdpsize(dev_t dev);

static struct bdevsw sdbdevsw = {
	/* open */	sdopen,
	/* close */	sdclose,
	/* strategy */	sdstrategy,
	/* ioctl */	sdioctl,
	/* dump */	eno_dump,
	/* psize */	sdpsize,
	/* flags */	D_DISK,
};

static int sdrawio(dev_t dev, struct uio *uio, int ioflag);

/* The raw devices, /dev/rdisk0 and so on: fsck and newfs use them. */
static struct cdevsw sdcdevsw = {
	/* open */	sdopen,
	/* close */	sdclose,
	/* read */	sdrawio,
	/* write */	sdrawio,
	/* ioctl */	sdioctl,
	/* stop */	eno_stop,
	/* reset */	eno_reset,
	/* ttys */	0,
	/* select */	eno_select,
	/* mmap */	eno_mmap,
	/* strategy */	eno_strat,
	/* getc */	eno_getc,
	/* putc */	eno_putc,
	/* type */	D_DISK,
};
static int gCDevMajor = -1;

/*
 * Property mailbox message.  Both tags we use have two 32-bit data words, so
 * one 32-byte message buffer is enough.  The buffer is page aligned both for
 * the mailbox's 16-byte requirement and to keep the cache operations local.
 */
struct BCM2835MboxMsg {
	uint32_t buf_size;
	uint32_t code;
	uint32_t tag;
	uint32_t val_buf_size;
	uint32_t val_len;
	uint32_t data0;
	uint32_t data1;
	uint32_t end_tag;
};

static struct BCM2835MboxMsg gMboxMsg __attribute__((aligned(4096)));

static inline volatile uint32_t *
sdhciReg(uint32_t off)
{
	return (volatile uint32_t *)(uintptr_t)(SDHCI_EMMC_VIRT + (off & ~3u));
}

static inline volatile uint32_t *
mboxReg(uint32_t off)
{
	return (volatile uint32_t *)(uintptr_t)(SDHCI_MBOX_VIRT + off);
}

static inline void
sdhciBarrier(void)
{
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 4" :: "r"(0) : "memory");
}

static int
statusToError(uint32_t status)
{
	uint32_t err = status >> 16;

	if (err & 0x0011u)	/* command timeout or data timeout */
		return -ETIMEDOUT;
	return -EIO;
}

static inline uint32_t
le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	    ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool
isHfsSignature(const uint8_t *p)
{
	return (p[0] == 0x48 && (p[1] == 0x2B || p[1] == 0x58)) ||
	    (p[0] == 0x42 && p[1] == 0x44);
}

static void
setStringProperty(IOService *service, const char *key, const char *value)
{
	OSString *str = OSString::withCString(value);

	if (str) {
		service->setProperty(key, str);
		str->release();
	}
}

static void
setNumberProperty(IOService *service, const char *key, uint64_t value,
		  unsigned int bits)
{
	OSNumber *num = OSNumber::withNumber((unsigned long long)value, bits);

	if (num) {
		service->setProperty(key, num);
		num->release();
	}
}

/*
 * The Arasan block loses successive register writes separated by fewer than
 * two SD clocks.  Six microseconds covers the slowest identification clock
 * (400 kHz), which is what U-Boot's BCM2835 driver uses as a safe bound.
 */
#define SDHCI_TWO_TICK_DELAY_US		6

uint32_t
BCM2835SDHCI::nowUs(void)
{
	return pe_arm_now_us();
}

void
BCM2835SDHCI::delayUs(uint32_t us)
{
	pe_arm_delay_us(us);
}

uint32_t
BCM2835SDHCI::regRead32(uint32_t off)
{
	return *sdhciReg(off);
}

uint16_t
BCM2835SDHCI::regRead16(uint32_t off)
{
	uint32_t val = *sdhciReg(off);
	uint32_t shift = (off & 2u) * 8u;

	return (uint16_t)(val >> shift);
}

uint8_t
BCM2835SDHCI::regRead8(uint32_t off)
{
	uint32_t val = *sdhciReg(off);
	uint32_t shift = (off & 3u) * 8u;

	return (uint8_t)(val >> shift);
}

void
BCM2835SDHCI::regWrite32(uint32_t off, uint32_t val)
{
	uint32_t now = nowUs();

	while ((uint32_t)(now - last_write_us) < SDHCI_TWO_TICK_DELAY_US)
		now = nowUs();

	*sdhciReg(off) = val;
	sdhciBarrier();
	last_write_us = nowUs();
}

void
BCM2835SDHCI::regWrite16(uint32_t off, uint16_t val)
{
	uint32_t old = *sdhciReg(off);
	uint32_t shift = (off & 2u) * 8u;
	uint32_t newval = (old & ~(0xFFFFu << shift)) |
	    ((uint32_t)val << shift);

	regWrite32(off, newval);
}

void
BCM2835SDHCI::regWrite8(uint32_t off, uint8_t val)
{
	uint32_t old = *sdhciReg(off);
	uint32_t shift = (off & 3u) * 8u;
	uint32_t newval = (old & ~(0xFFu << shift)) |
	    ((uint32_t)val << shift);

	regWrite32(off, newval);
}

uint32_t
BCM2835SDHCI::fifoRead(void)
{
	uint32_t val = *(volatile uint32_t *)(uintptr_t)
	    (SDHCI_EMMC_VIRT + SDHCI_BUFFER_DATA);

	sdhciBarrier();
	return val;
}

void
BCM2835SDHCI::fifoWrite(uint32_t val)
{
	*(volatile uint32_t *)(uintptr_t)
	    (SDHCI_EMMC_VIRT + SDHCI_BUFFER_DATA) = val;
	sdhciBarrier();
}

bool
BCM2835SDHCI::waitInhibit(uint32_t timeout_us)
{
	uint32_t start = nowUs();

	for (;;) {
		uint32_t state = regRead32(SDHCI_PRESENT_STATE);

		if ((state & (SDHCI_PRES_CMD_INHIBIT |
		    SDHCI_PRES_DATA_INHIBIT)) == 0)
			return true;
		if ((uint32_t)(nowUs() - start) >= timeout_us)
			return false;
		delayUs(1);
	}
}

int
BCM2835SDHCI::waitStatus(uint32_t want, uint32_t timeout_us,
			 uint32_t *status)
{
	uint32_t start = nowUs();

	for (;;) {
		uint32_t s = regRead32(SDHCI_INT_STATUS);

		if (status)
			*status = s;
		if ((s & SDHCI_INT_ERROR) || (s & 0xFFFF0000u))
			return statusToError(s);
		if ((s & want) == want)
			return 0;
		if ((uint32_t)(nowUs() - start) >= timeout_us)
			return -ETIMEDOUT;
		delayUs(1);
	}
}

void
BCM2835SDHCI::resetCmdData(void)
{
	uint32_t start;

	regWrite8(SDHCI_SOFTWARE_RESET, SDHCI_RESET_CMD | SDHCI_RESET_DATA);
	start = nowUs();
	while (regRead8(SDHCI_SOFTWARE_RESET) &
	    (SDHCI_RESET_CMD | SDHCI_RESET_DATA)) {
		if ((uint32_t)(nowUs() - start) >= 100000)
			break;
		delayUs(10);
	}
}

bool
BCM2835SDHCI::mboxCall(uint32_t tag, uint32_t val_len, uint32_t data0,
		       uint32_t data1)
{
	volatile uint32_t *mbox = mboxReg(0);
	uint32_t start;
	ppnum_t pn;
	uint32_t phys;
	uint32_t bus;
	uint32_t val;

	gMboxMsg.buf_size = sizeof(gMboxMsg);
	gMboxMsg.code = 0;
	gMboxMsg.tag = tag;
	gMboxMsg.val_buf_size = 8;
	gMboxMsg.val_len = val_len;
	gMboxMsg.data0 = data0;
	gMboxMsg.data1 = data1;
	gMboxMsg.end_tag = 0;

	arm_dcache_clean_range((uint32_t)(uintptr_t)&gMboxMsg,
	    sizeof(gMboxMsg));

	pn = pmap_find_phys(kernel_pmap, (addr64_t)(uintptr_t)&gMboxMsg);
	if (pn == 0)
		return false;
	phys = ((uint32_t)pn << 12) |
	    ((uintptr_t)&gMboxMsg & 0xFFFu);
	bus = MBOX_GPU_BUS_OFFSET | phys;

	start = nowUs();

	/* Drain any stale response. */
	while ((mbox[MBOX_STATUS / 4] & MBOX_EMPTY) == 0) {
		val = mbox[MBOX_READ / 4];
		(void)val;
		if ((uint32_t)(nowUs() - start) >= 100000)
			return false;
	}

	/* Wait for room in mailbox 1. */
	while (mbox[MBOX1_STATUS / 4] & MBOX_FULL) {
		if ((uint32_t)(nowUs() - start) >= 100000)
			return false;
	}

	mbox[MBOX_WRITE / 4] = bus | MBOX_PROP_CHANNEL;
	sdhciBarrier();

	/* Wait for the VC response. */
	while (mbox[MBOX_STATUS / 4] & MBOX_EMPTY) {
		if ((uint32_t)(nowUs() - start) >= 100000)
			return false;
	}

	val = mbox[MBOX_READ / 4];
	if ((val & 0xFu) != MBOX_PROP_CHANNEL || (val & ~0xFu) != bus)
		return false;

	arm_dcache_inval_range((uint32_t)(uintptr_t)&gMboxMsg,
	    sizeof(gMboxMsg));

	if (gMboxMsg.code != 0x80000000u || !(gMboxMsg.val_len & 0x80000000u))
		return false;

	return true;
}

bool
BCM2835SDHCI::mboxPowerOn(void)
{
	if (!mboxCall(MBOX_TAG_SET_POWER_STATE, 8, MBOX_POWER_DEVICE_SDHCI,
	    MBOX_POWER_STATE_ON))
		return false;

	return (gMboxMsg.data1 & 1u) != 0;
}

uint32_t
BCM2835SDHCI::mboxGetClockRate(void)
{
	if (!mboxCall(MBOX_TAG_GET_CLOCK_RATE, 4, MBOX_CLOCK_ID_EMMC, 0))
		return 0;

	return gMboxMsg.data1;
}

bool
BCM2835SDHCI::setClock(uint32_t target_hz)
{
	uint32_t base;
	uint32_t field = 0;
	uint32_t clk;
	uint32_t start;
	uint16_t version;

	if (!waitInhibit(20000))
		return false;

	regWrite16(SDHCI_CLOCK_CONTROL, 0);
	if (target_hz == 0)
		return true;

	base = emmc_clock_hz ? emmc_clock_hz : 250000000u;

	version = regRead16(SDHCI_HOST_VERSION) & 0xFFu;
	if (version >= 2) {
		/*
		 * SDHCI 3.0: the hardware divider is even, and the
		 * register field is half of it.  A field of zero selects
		 * the undivided base clock.
		 */
		uint32_t real_div;

		if (base <= target_hz) {
			real_div = 1;
		} else {
			for (real_div = 2; real_div < 2046; real_div += 2) {
				if (base / real_div <= target_hz)
					break;
			}
		}
		field = real_div >> 1;
		if (field > 0x3FF)
			field = 0x3FF;
	} else {
		/* SDHCI 2.0: power-of-two dividers. */
		uint32_t div;

		for (div = 1; div < 256; div <<= 1) {
			if (base / div <= target_hz)
				break;
		}
		field = div >> 1;
		if (field > 0xFF)
			field = 0xFF;
	}

	clk = ((field & 0xFFu) << 8) |
	    (((field >> 8) & 0x3u) << 6) |
	    SDHCI_CLOCK_INT_EN;
	regWrite16(SDHCI_CLOCK_CONTROL, (uint16_t)clk);

	start = nowUs();
	while ((regRead16(SDHCI_CLOCK_CONTROL) &
	    SDHCI_CLOCK_INT_STABLE) == 0) {
		if ((uint32_t)(nowUs() - start) >= 20000)
			return false;
		delayUs(10);
	}

	regWrite16(SDHCI_CLOCK_CONTROL,
	    (uint16_t)(clk | SDHCI_CLOCK_SD_EN));
	delayUs(100);

	return true;
}

bool
BCM2835SDHCI::controllerInit(void)
{
	uint32_t start;

	(void)mboxPowerOn();
	delayUs(1000);

	emmc_clock_hz = mboxGetClockRate();

	/* Reset the controller completely. */
	regWrite8(SDHCI_SOFTWARE_RESET, SDHCI_RESET_ALL);
	start = nowUs();
	while (regRead8(SDHCI_SOFTWARE_RESET) & SDHCI_RESET_ALL) {
		if ((uint32_t)(nowUs() - start) >= 100000)
			return false;
		delayUs(10);
	}

	/* One-bit bus, no DMA, standard speed. */
	regWrite8(SDHCI_HOST_CONTROL, 0);
	regWrite16(SDHCI_HOST_CONTROL2, 0);

	/* 3.3 V and bus power on. */
	regWrite8(SDHCI_POWER_CONTROL, 0x0F);
	delayUs(1000);

	regWrite8(SDHCI_TIMEOUT_CONTROL, 0x0E);

	regWrite32(SDHCI_INT_STATUS_ENABLE,
	    SDHCI_STATUS_NORMAL_ENABLE |
	    (SDHCI_ERROR_ENABLE_ALL << 16));
	regWrite32(SDHCI_INT_SIGNAL_ENABLE, 0);
	regWrite32(SDHCI_INT_STATUS, 0xFFFFFFFFu);

	if (emmc_clock_hz == 0) {
		IOLog("BCM2835SDHCI: EMMC clock query failed, assuming 250 MHz\n");
		emmc_clock_hz = 250000000u;
	}

	if (!setClock(400000))
		return false;

	delayUs(1000);

	start = nowUs();
	while ((regRead32(SDHCI_PRESENT_STATE) &
	    SDHCI_PRES_CARD_PRESENT) == 0) {
		if ((uint32_t)(nowUs() - start) >= 100000) {
			IOLog("BCM2835SDHCI: no SD card\n");
			return false;
		}
		delayUs(10);
	}

	writable = true;	/* a microSD card has no write-protect switch */

	return true;
}

int
BCM2835SDHCI::command(uint8_t index, uint32_t arg, uint8_t resp_type,
		      bool crc, bool index_check, bool data, bool read,
		      uint32_t blocks, uint32_t *resp)
{
	uint32_t mode = 0;
	uint32_t cmd;
	uint32_t word;
	int err;

	if (!waitInhibit(20000))
		return -EBUSY;

	regWrite32(SDHCI_INT_STATUS, 0xFFFFFFFFu);
	regWrite8(SDHCI_TIMEOUT_CONTROL, 0x0E);

	if (data) {
		if (blocks == 0)
			return -EINVAL;
		regWrite32(SDHCI_BLOCK_SIZE,
		    SD_SECTOR_SIZE | (blocks << 16));
	}

	regWrite32(SDHCI_ARGUMENT, arg);

	if (data) {
		mode |= SDHCI_TRNS_BLK_CNT_EN;
		if (read)
			mode |= SDHCI_TRNS_READ;
		if (blocks > 1)
			mode |= SDHCI_TRNS_MULTI | SDHCI_TRNS_ACMD12;
	}

	cmd = ((uint32_t)index << 8) | resp_type;
	if (crc)
		cmd |= SDHCI_CMD_CRC;
	if (index_check)
		cmd |= SDHCI_CMD_INDEX;
	if (data)
		cmd |= SDHCI_CMD_DATA;

	word = (mode & 0xFFFFu) | (cmd << 16);
	regWrite32(SDHCI_TRANSFER_MODE, word);

	err = waitStatus(SDHCI_INT_CMD_COMPLETE, 100000, NULL);
	if (err) {
		resetCmdData();
		return err;
	}

	if (resp) {
		resp[0] = regRead32(SDHCI_RESPONSE0);
		resp[1] = regRead32(SDHCI_RESPONSE1);
		resp[2] = regRead32(SDHCI_RESPONSE2);
		resp[3] = regRead32(SDHCI_RESPONSE3);
	}

	if (data)
		regWrite32(SDHCI_INT_STATUS, SDHCI_INT_CMD_COMPLETE);
	else
		regWrite32(SDHCI_INT_STATUS,
		    SDHCI_INT_CMD_COMPLETE | SDHCI_INT_XFER_COMPLETE);

	return 0;
}

int
BCM2835SDHCI::transferData(bool read, uint32_t blocks, void *data)
{
	uint8_t *p = (uint8_t *)data;
	uint32_t want = read ? SDHCI_INT_BUF_RD_READY :
	    SDHCI_INT_BUF_WR_READY;
	uint16_t acmd12err;
	uint32_t i;
	int err;

	for (i = 0; i < blocks; i++) {
		err = waitStatus(want, 100000, NULL);
		if (err) {
			resetCmdData();
			return err;
		}
		regWrite32(SDHCI_INT_STATUS, want);

		if (read) {
			uint32_t w;

			for (w = 0; w < SD_SECTOR_SIZE / 4; w++)
				bounce[w] = fifoRead();
			bcopy(bounce, p, SD_SECTOR_SIZE);
		} else {
			uint32_t w;

			bcopy(p, bounce, SD_SECTOR_SIZE);
			for (w = 0; w < SD_SECTOR_SIZE / 4; w++)
				fifoWrite(bounce[w]);
		}
		p += SD_SECTOR_SIZE;
	}

	err = waitStatus(SDHCI_INT_XFER_COMPLETE, 100000, NULL);
	if (err) {
		resetCmdData();
		return err;
	}

	acmd12err = regRead16(SDHCI_AUTO_CMD12_ERR_STATUS);
	if (acmd12err & 0x0016u) {
		resetCmdData();
		return -EIO;
	}

	regWrite32(SDHCI_INT_STATUS, SDHCI_INT_XFER_COMPLETE);
	return 0;
}

int
BCM2835SDHCI::readSectorsLocked(uint64_t sector, uint32_t count, void *data)
{
	uint8_t *p = (uint8_t *)data;
	uint64_t total_sectors = total_bytes / SD_SECTOR_SIZE;

	if (sector > total_sectors ||
	    count > total_sectors - sector)
		return -EINVAL;

	while (count) {
		uint32_t n = count > SD_MAX_TRANSFER_BLOCKS ?
		    SD_MAX_TRANSFER_BLOCKS : count;
		uint32_t arg = high_capacity ? (uint32_t)sector :
		    (uint32_t)(sector * SD_SECTOR_SIZE);
		uint32_t resp[4];
		int err;

		err = command(n > 1 ? SD_CMD_READ_MULTIPLE_BLOCK :
		    SD_CMD_READ_SINGLE_BLOCK, arg,
		    SDHCI_CMD_RESP_SHORT, true, true, true, true, n, resp);
		if (err)
			return err;
		if (resp[0] & SD_R1_ERRORS) {
			resetCmdData();
			return -EIO;
		}

		err = transferData(true, n, p);
		if (err)
			return err;

		sector += n;
		count -= n;
		p += n * SD_SECTOR_SIZE;
	}

	return 0;
}

int
BCM2835SDHCI::writeSectorsLocked(uint64_t sector, uint32_t count,
				 const void *data)
{
	const uint8_t *p = (const uint8_t *)data;
	uint64_t total_sectors = total_bytes / SD_SECTOR_SIZE;

	if (sector > total_sectors ||
	    count > total_sectors - sector)
		return -EINVAL;

	while (count) {
		uint32_t n = count > SD_MAX_TRANSFER_BLOCKS ?
		    SD_MAX_TRANSFER_BLOCKS : count;
		uint32_t arg = high_capacity ? (uint32_t)sector :
		    (uint32_t)(sector * SD_SECTOR_SIZE);
		uint32_t resp[4];
		int err;

		err = command(n > 1 ? SD_CMD_WRITE_MULTIPLE_BLOCK :
		    SD_CMD_WRITE_SINGLE_BLOCK, arg,
		    SDHCI_CMD_RESP_SHORT, true, true, true, false, n, resp);
		if (err)
			return err;
		if (resp[0] & SD_R1_ERRORS) {
			resetCmdData();
			return -EIO;
		}

		err = transferData(false, n, (void *)p);
		if (err)
			return err;

		sector += n;
		count -= n;
		p += n * SD_SECTOR_SIZE;
	}

	return 0;
}

bool
BCM2835SDHCI::cardInit(void)
{
	uint32_t resp[4];
	uint32_t cid[4];
	uint32_t csd_resp[4];
	uint32_t ocr = 0;
	uint32_t c_size;
	uint32_t c_size_mult;
	uint32_t read_bl_len;
	uint8_t csd[16];
	bool sdcard_v2 = false;
	bool ready = false;
	int err;
	int i;

	/* CMD0: go to idle state. */
	err = command(SD_CMD_GO_IDLE_STATE, 0, SDHCI_CMD_RESP_NONE,
	    false, false, false, false, 0, NULL);
	if (err)
		return false;
	delayUs(1000);

	/* CMD8: probe SD v2.0 and the supplied voltage. */
	err = command(SD_CMD_SEND_IF_COND, 0x1AA, SDHCI_CMD_RESP_SHORT,
	    true, true, false, false, 0, resp);
	if (err == -ETIMEDOUT) {
		/* An SD v1.x card does not answer CMD8. */
		sdcard_v2 = false;
	} else if (err) {
		return false;
	} else {
		if ((resp[0] & 0xFFFu) != 0x1AA)
			return false;
		sdcard_v2 = true;
	}

	/* ACMD41: wait for the card to finish its power-up. */
	for (i = 0; i < 100; i++) {
		uint32_t arg;

		err = command(SD_CMD_APP_CMD, 0, SDHCI_CMD_RESP_SHORT,
		    true, true, false, false, 0, resp);
		if (err)
			return false;
		if (resp[0] & SD_R1_ERRORS)
			return false;

		arg = 0x00FF8000u | (sdcard_v2 ? 0x40000000u : 0);
		err = command(SD_ACMD_SEND_OP_COND, arg,
		    SDHCI_CMD_RESP_SHORT, false, false, false, false, 0,
		    resp);
		if (err)
			return false;

		ocr = resp[0];
		if (ocr & 0x80000000u) {
			ready = true;
			break;
		}
		delayUs(10000);
	}
	if (!ready)
		return false;

	high_capacity = (ocr & 0x40000000u) != 0;

	/* CMD2: CID. */
	err = command(SD_CMD_ALL_SEND_CID, 0, SDHCI_CMD_RESP_LONG,
	    true, false, false, false, 0, cid);
	if (err)
		return false;

	/* CMD3: obtain the relative card address. */
	err = command(SD_CMD_SEND_RELATIVE_ADDR, 0, SDHCI_CMD_RESP_SHORT,
	    true, true, false, false, 0, resp);
	if (err)
		return false;
	rca = (resp[0] >> 16) & 0xFFFFu;

	/* CMD9: read the CSD, which describes the card's capacity. */
	err = command(SD_CMD_SEND_CSD, rca << 16, SDHCI_CMD_RESP_LONG,
	    true, false, false, false, 0, csd_resp);
	if (err)
		return false;

	/*
	 * The SDHCI packs a 136-bit response into four registers: RSP0 has
	 * bytes 11..14, RSP1 has 7..10, RSP2 has 3..6 and RSP3 has 0..2.
	 * Put it back into the byte order used by the SD specification.
	 */
	csd[0] = (uint8_t)(csd_resp[3] >> 16);
	csd[1] = (uint8_t)(csd_resp[3] >> 8);
	csd[2] = (uint8_t)csd_resp[3];
	csd[3] = (uint8_t)(csd_resp[2] >> 24);
	csd[4] = (uint8_t)(csd_resp[2] >> 16);
	csd[5] = (uint8_t)(csd_resp[2] >> 8);
	csd[6] = (uint8_t)csd_resp[2];
	csd[7] = (uint8_t)(csd_resp[1] >> 24);
	csd[8] = (uint8_t)(csd_resp[1] >> 16);
	csd[9] = (uint8_t)(csd_resp[1] >> 8);
	csd[10] = (uint8_t)csd_resp[1];
	csd[11] = (uint8_t)(csd_resp[0] >> 24);
	csd[12] = (uint8_t)(csd_resp[0] >> 16);
	csd[13] = (uint8_t)(csd_resp[0] >> 8);
	csd[14] = (uint8_t)csd_resp[0];
	csd[15] = 0;

	if ((csd[0] >> 6) == 1) {
		/* CSD version 2.0 (SDHC/SDXC). */
		c_size = ((uint32_t)(csd[7] & 0x3Fu) << 16) |
		    ((uint32_t)csd[8] << 8) | csd[9];
		total_bytes = ((uint64_t)c_size + 1) * 512ULL * 1024ULL;
		high_capacity = true;
	} else if ((csd[0] >> 6) == 0) {
		/* CSD version 1.0 (standard-capacity SD). */
		c_size = ((uint32_t)(csd[6] & 0x03u) << 10) |
		    ((uint32_t)csd[7] << 2) | (csd[8] >> 6);
		c_size_mult = ((uint32_t)(csd[9] & 0x03u) << 1) |
		    (csd[10] >> 7);
		read_bl_len = csd[5] & 0x0Fu;
		total_bytes = ((uint64_t)c_size + 1) *
		    (1ULL << (c_size_mult + 2)) *
		    (1ULL << read_bl_len);
		high_capacity = false;
	} else {
		return false;
	}

	if (total_bytes == 0)
		return false;

	/* CMD7: select the card. */
	err = command(SD_CMD_SELECT_CARD, rca << 16, SDHCI_CMD_RESP_BUSY,
	    true, true, false, false, 0, resp);
	if (err)
		return false;
	if (resp[0] & SD_R1_ERRORS)
		return false;
	delayUs(1000);

	/* CMD16: fix the block length at 512 bytes. */
	err = command(SD_CMD_SET_BLOCKLEN, SD_SECTOR_SIZE,
	    SDHCI_CMD_RESP_SHORT, true, true, false, false, 0, resp);
	if (err)
		return false;
	if (resp[0] & SD_R1_ERRORS)
		return false;

	/*
	 * Identification and CMD16 use the 400 kHz clock.  Standard-speed
	 * data transfers use up to 25 MHz.
	 */
	if (!setClock(25000000))
		IOLog("BCM2835SDHCI: clock switch failed, continuing at 400 kHz\n");

	card_present = true;
	whole_sector_size = SD_SECTOR_SIZE;
	writable = true;	/* a microSD card has no write-protect switch */

	return true;
}

bool
BCM2835SDHCI::mbrDetect(void)
{
	uint64_t total_sectors = total_bytes / SD_SECTOR_SIZE;
	uint32_t valid = 0;
	bool gpt_protective = false;

	partition_count = 0;
	for (uint32_t i = 0; i < MBR_PARTITION_COUNT; i++) {
		partitions[i].valid = false;
		partitions[i].hfs = false;
		partitions[i].type = 0;
		partitions[i].base_sector = 0;
		partitions[i].sector_count = 0;
		partitions[i].sector_size = SD_SECTOR_SIZE;
		partitions[i].media = NULL;
	}

	if (readSectorsLocked(0, 1, sector_buf) != 0)
		return false;

	if (sector_buf[MBR_SIGNATURE_OFFSET] != 0x55 ||
	    sector_buf[MBR_SIGNATURE_OFFSET + 1] != 0xAA)
		return hfsDetect();

	for (uint32_t i = 0; i < MBR_PARTITION_COUNT; i++) {
		const uint8_t *entry = sector_buf + MBR_PARTITION_TABLE_OFFSET +
		    i * MBR_PARTITION_ENTRY_SIZE;
		uint8_t type = entry[4];
		uint64_t start = le32(entry + 8);
		uint64_t count = le32(entry + 12);

		if (type == 0 || count == 0)
			continue;
		if (type == MBR_TYPE_GPT_PROTECTIVE) {
			gpt_protective = true;
			IOLog("BCM2835SDHCI: GPT protective MBR ignored\n");
			continue;
		}
		if (type == MBR_TYPE_EXTENDED || type == MBR_TYPE_EXTENDED_LBA ||
		    type == MBR_TYPE_LINUX_EXTENDED) {
			IOLog("BCM2835SDHCI: extended partition %u ignored\n",
			    i + 1);
			continue;
		}
		if (start == 0 || start >= total_sectors ||
		    count > total_sectors - start) {
			IOLog("BCM2835SDHCI: invalid MBR partition %u\n",
			    i + 1);
			continue;
		}

		partitions[i].valid = true;
		partitions[i].type = type;
		partitions[i].base_sector = start;
		partitions[i].sector_count = count;
		partitions[i].sector_size = SD_SECTOR_SIZE;
		valid++;
	}

	partition_count = valid;
	if (valid == 0 && gpt_protective)
		return false;
	if (valid == 0)
		return hfsDetect();

	for (uint32_t i = 0; i < MBR_PARTITION_COUNT; i++) {
		if (!partitions[i].valid)
			continue;
		if (readSectorsLocked(partitions[i].base_sector + 2, 1,
		    sector_buf) != 0)
			continue;
		if (isHfsSignature(sector_buf))
			partitions[i].hfs = true;
	}

	return true;
}

bool
BCM2835SDHCI::hfsDetect(void)
{
	if (readSectorsLocked(2, 1, sector_buf) != 0)
		return false;

	if (isHfsSignature(sector_buf)) {
		hfs = true;
		return true;
	}

	return false;
}

bool
BCM2835SDHCI::registerBlockDevice(void)
{
	int major;

	if (gBDevMajor >= 0)
		return true;

	major = bdevsw_add(-1, &sdbdevsw);
	if (major < 0) {
		IOLog("BCM2835SDHCI: bdevsw_add failed (%d)\n", major);
		return false;
	}

	gBDevMajor = major;
	gCDevMajor = cdevsw_add_with_bdev(-1, &sdcdevsw, gBDevMajor);
	if (gCDevMajor < 0)
		IOLog("BCM2835SDHCI: no raw devices\n");
	return true;
}

bool
BCM2835SDHCI::getRegion(uint32_t disk_minor, uint64_t *base_sector,
			uint64_t *sector_count, uint32_t *sector_size) const
{
	if (!card_present)
		return false;

	if (disk_minor == 0) {
		*base_sector = 0;
		*sector_count = total_bytes / SD_SECTOR_SIZE;
		*sector_size = whole_sector_size;
		return true;
	}

	if (disk_minor <= MBR_PARTITION_COUNT) {
		const BCM2835MBRPartition &p = partitions[disk_minor - 1];

		if (p.valid) {
			*base_sector = p.base_sector;
			*sector_count = p.sector_count;
			*sector_size = p.sector_size;
			return true;
		}
	}

	return false;
}

bool
BCM2835SDHCI::setRegionSectorSize(uint32_t disk_minor, uint32_t size)
{
	if (disk_minor == 0) {
		whole_sector_size = size;
		return true;
	}

	if (disk_minor <= MBR_PARTITION_COUNT &&
	    partitions[disk_minor - 1].valid) {
		partitions[disk_minor - 1].sector_size = size;
		return true;
	}

	return false;
}

bool
BCM2835SDHCI::createMedia(void)
{
	media = new IOMedia;
	if (!media)
		return false;
	if (!media->init()) {
		media->release();
		media = NULL;
		return false;
	}

	setStringProperty(media, kIOBSDNameKey, "disk0");
	setNumberProperty(media, kIOBSDMajorKey, (uint64_t)gBDevMajor, 32);
	setNumberProperty(media, kIOBSDMinorKey, 0, 32);
	setNumberProperty(media, "Size", total_bytes, 64);
	setNumberProperty(media, "Preferred Block Size", SD_SECTOR_SIZE, 32);
	if (partition_count == 0 && hfs)
		setStringProperty(media, "Content", "Apple_HFS");
	media->setProperty("Whole", kOSBooleanTrue);
	media->setProperty("Leaf", partition_count == 0 ? kOSBooleanTrue :
	    kOSBooleanFalse);

	if (!media->attach(this)) {
		media->release();
		media = NULL;
		return false;
	}

	media->registerService();

	for (uint32_t i = 0; i < MBR_PARTITION_COUNT; i++) {
		IOMedia *pmedia;
		char name[16];

		if (!partitions[i].valid)
			continue;

		pmedia = new IOMedia;
		if (!pmedia) {
			IOLog("BCM2835SDHCI: no memory for disk0s%u media\n",
			    i + 1);
			continue;
		}
		if (!pmedia->init()) {
			pmedia->release();
			IOLog("BCM2835SDHCI: disk0s%u media init failed\n",
			    i + 1);
			continue;
		}

		snprintf(name, sizeof(name), "disk0s%u", i + 1);
		setStringProperty(pmedia, kIOBSDNameKey, name);
		setNumberProperty(pmedia, kIOBSDMajorKey,
		    (uint64_t)gBDevMajor, 32);
		setNumberProperty(pmedia, kIOBSDMinorKey, i + 1, 32);
		setNumberProperty(pmedia, "Size",
		    partitions[i].sector_count * SD_SECTOR_SIZE, 64);
		setNumberProperty(pmedia, "Base",
		    partitions[i].base_sector * SD_SECTOR_SIZE, 64);
		setNumberProperty(pmedia, "Preferred Block Size",
		    SD_SECTOR_SIZE, 32);
		if (partitions[i].hfs)
			setStringProperty(pmedia, "Content", "Apple_HFS");
		pmedia->setProperty("Whole", kOSBooleanFalse);
		pmedia->setProperty("Leaf", kOSBooleanTrue);

		if (!pmedia->attach(media)) {
			pmedia->release();
			IOLog("BCM2835SDHCI: disk0s%u attach failed\n", i + 1);
			continue;
		}
		pmedia->registerService();
		partitions[i].media = pmedia;
	}

	return true;
}

void
BCM2835SDHCI::registerDevfsNode(void)
{
	bool attempted[MBR_PARTITION_COUNT + 1];
	bool created[MBR_PARTITION_COUNT + 1];

	if (!lock || gBDevMajor < 0 || !card_present)
		return;

	for (uint32_t i = 0; i <= MBR_PARTITION_COUNT; i++) {
		attempted[i] = false;
		created[i] = false;
	}

	IOLockLock(lock);
	for (uint32_t i = 0; i <= MBR_PARTITION_COUNT; i++) {
		dev_t dev;

		if (i > 0 && !partitions[i - 1].valid)
			continue;
		if (devfs_nodes[i] != NULL)
			continue;

		dev = makedev(gBDevMajor, i);
		attempted[i] = true;
		if (i == 0) {
			devfs_nodes[i] = devfs_make_node(dev, DEVFS_BLOCK,
			    UID_ROOT, GID_OPERATOR, 0600, "disk0");
		} else {
			devfs_nodes[i] = devfs_make_node(dev, DEVFS_BLOCK,
			    UID_ROOT, GID_OPERATOR, 0600, "disk0s%u", i);
		}
		created[i] = (devfs_nodes[i] != NULL);
		if (gCDevMajor >= 0 && i == 0)
			(void)devfs_make_node(makedev(gCDevMajor, i), DEVFS_CHAR,
			    UID_ROOT, GID_OPERATOR, 0600, "rdisk0");
		else if (gCDevMajor >= 0)
			(void)devfs_make_node(makedev(gCDevMajor, i), DEVFS_CHAR,
			    UID_ROOT, GID_OPERATOR, 0600, "rdisk0s%u", i);
	}
	IOLockUnlock(lock);

	for (uint32_t i = 0; i <= MBR_PARTITION_COUNT; i++) {
		if (created[i]) {
			if (i == 0)
				IOLog("BCM2835SDHCI: created /dev/disk0\n");
			else
				IOLog("BCM2835SDHCI: created /dev/disk0s%u\n", i);
		} else if (attempted[i]) {
			if (i == 0)
				IOLog("BCM2835SDHCI: devfs_make_node(disk0) failed\n");
			else
				IOLog("BCM2835SDHCI: devfs_make_node(disk0s%u) failed\n",
				    i);
		}
	}
}

void
BCM2835SDHCI::releaseMedia(void)
{
	for (uint32_t i = 0; i < MBR_PARTITION_COUNT; i++) {
		if (partitions[i].media) {
			partitions[i].media->release();
			partitions[i].media = NULL;
		}
	}
	if (media) {
		media->release();
		media = NULL;
	}
}

void
BCM2835SDHCI::cleanup(void)
{
	if (gSDHCI == this)
		gSDHCI = NULL;
	if (lock) {
		IOLockFree(lock);
		lock = NULL;
	}
	releaseMedia();
}

bool
BCM2835SDHCI::start(IOService *provider)
{
	if (!super::start(provider))
		return false;

	lock = NULL;
	media = NULL;
	emmc_clock_hz = 0;
	whole_sector_size = SD_SECTOR_SIZE;
	partition_count = 0;
	rca = 0;
	last_write_us = 0;
	total_bytes = 0;
	card_present = false;
	high_capacity = false;
	writable = false;
	hfs = false;
	for (uint32_t i = 0; i < MBR_PARTITION_COUNT; i++) {
		partitions[i].valid = false;
		partitions[i].hfs = false;
		partitions[i].type = 0;
		partitions[i].base_sector = 0;
		partitions[i].sector_count = 0;
		partitions[i].sector_size = SD_SECTOR_SIZE;
		partitions[i].media = NULL;
	}
	for (uint32_t i = 0; i <= MBR_PARTITION_COUNT; i++)
		devfs_nodes[i] = NULL;

	gDriverStarted = true;

	lock = IOLockAlloc();
	if (!lock)
		return false;

	if (!controllerInit()) {
		cleanup();
		return false;
	}

	if (!cardInit()) {
		IOLog("BCM2835SDHCI: SD card identification failed\n");
		cleanup();
		return false;
	}

	gSDHCI = this;

	(void)mbrDetect();

	if (!registerBlockDevice()) {
		cleanup();
		return false;
	}

	if (!createMedia()) {
		cleanup();
		return false;
	}

	if (partition_count > 0) {
		IOLog("BCM2835SDHCI: disk0 %u MiB MBR, %u partition%s, "
		    "%u Hz EMMC clock\n",
		    (uint32_t)(total_bytes >> 20), partition_count,
		    partition_count == 1 ? "" : "s", emmc_clock_hz);
		for (uint32_t i = 0; i < MBR_PARTITION_COUNT; i++) {
			if (!partitions[i].valid)
				continue;
			IOLog("BCM2835SDHCI: disk0s%u type 0x%02x, %u sectors%s\n",
			    i + 1, partitions[i].type,
			    (uint32_t)partitions[i].sector_count,
			    partitions[i].hfs ? " (HFS)" : "");
		}
	} else {
		IOLog("BCM2835SDHCI: disk0 %u MiB%s, %u Hz EMMC clock\n",
		    (uint32_t)(total_bytes >> 20), hfs ? " (HFS)" : "",
		    emmc_clock_hz);
	}

	if (devfs_is_ready())
		registerDevfsNode();

	return true;
}

void
BCM2835SDHCI::stop(IOService *provider)
{
	cleanup();
	super::stop(provider);
}

void
BCM2835SDHCI::free(void)
{
	cleanup();
	super::free();
}

int
BCM2835SDHCI::readBlocks(uint64_t sector, uint32_t count, void *data)
{
	int err;

	if (!lock || !card_present || count == 0)
		return -ENXIO;

	IOLockLock(lock);
	err = readSectorsLocked(sector, count, data);
	IOLockUnlock(lock);

	return err;
}

int
BCM2835SDHCI::writeBlocks(uint64_t sector, uint32_t count,
			  const void *data)
{
	int err;

	if (!lock || !card_present || count == 0)
		return -ENXIO;

	IOLockLock(lock);
	err = writeSectorsLocked(sector, count, data);
	IOLockUnlock(lock);

	return err;
}

/* ---------------------------------------------------------------------- */
/* BSD block device                                                        */
/* ---------------------------------------------------------------------- */

#define SD_RAW_CHUNK	(64 * 1024)

/* read() and write() on a raw device, in whole sectors. */
static int
sdrawio(dev_t dev, struct uio *uio, __unused int ioflag)
{
	uint64_t base, count, sector;
	uint32_t sector_size;
	void *buf;
	int err = 0;

	if (!gSDHCI || !gSDHCI->getRegion(minor(dev), &base, &count, &sector_size))
		return ENXIO;
	if (uio_offset(uio) < 0 || (uio_offset(uio) % SD_SECTOR_SIZE) != 0 ||
	    (uio_resid(uio) % SD_SECTOR_SIZE) != 0)
		return EINVAL;
	buf = IOMalloc(SD_RAW_CHUNK);
	if (buf == NULL)
		return ENOMEM;

	while (err == 0 && uio_resid(uio) > 0) {
		uint64_t n = uio_resid(uio);

		sector = uio_offset(uio) / SD_SECTOR_SIZE;
		if (sector >= count)
			break;			/* the end of the disk */
		if (n > SD_RAW_CHUNK)
			n = SD_RAW_CHUNK;
		if (n > (count - sector) * SD_SECTOR_SIZE)
			n = (count - sector) * SD_SECTOR_SIZE;
		if (uio_rw(uio) == UIO_READ) {
			err = gSDHCI->readBlocks(base + sector,
			    (uint32_t)(n / SD_SECTOR_SIZE), buf);
			if (err == 0)
				err = uiomove((const char *)buf, (int)n, uio);
		} else {
			err = uiomove((const char *)buf, (int)n, uio);
			if (err == 0)
				err = gSDHCI->writeBlocks(base + sector,
				    (uint32_t)(n / SD_SECTOR_SIZE), buf);
		}
		if (err < 0)
			err = -err;
	}
	IOFree(buf, SD_RAW_CHUNK);
	return err;
}

static int
sdopen(dev_t dev, int flags, __unused int devtype, __unused struct proc *p)
{
	uint64_t base_sector, sector_count;
	uint32_t sector_size;

	if (gSDHCI == NULL ||
	    !gSDHCI->getRegion(minor(dev), &base_sector, &sector_count,
	    &sector_size))
		return ENXIO;
	if ((flags & FWRITE) && !gSDHCI->isWritable())
		return EROFS;

	return 0;
}

static int
sdclose(__unused dev_t dev, __unused int flags, __unused int devtype,
	__unused struct proc *p)
{
	return 0;
}

static void
sdstrategy(struct buf *bp)
{
	BCM2835SDHCI *sd = gSDHCI;
	caddr_t vaddr;
	uint64_t offset;
	uint64_t len;
	uint64_t byte_size;
	uint64_t base_sector;
	uint64_t sector_count;
	uint32_t sector_size;
	uint32_t disk_minor = minor(buf_device(bp));
	int err = 0;

	if (sd == NULL ||
	    !sd->getRegion(disk_minor, &base_sector, &sector_count,
	    &sector_size)) {
		buf_seterror(bp, ENXIO);
		buf_biodone(bp);
		return;
	}

	byte_size = sector_count * SD_SECTOR_SIZE;
	buf_setresid(bp, buf_count(bp));

	offset = (uint64_t)buf_blkno(bp) * (uint64_t)sector_size;
	if (offset >= byte_size) {
		if (offset > byte_size)
			buf_seterror(bp, EINVAL);
		buf_biodone(bp);
		return;
	}

	len = (uint64_t)buf_count(bp);
	if (offset + len > byte_size) {
		len = byte_size - offset;
		buf_setcount(bp, (int)len);
	}

	if ((offset & (SD_SECTOR_SIZE - 1)) != 0 ||
	    (len & (SD_SECTOR_SIZE - 1)) != 0) {
		buf_seterror(bp, EINVAL);
		buf_biodone(bp);
		return;
	}

	if (!(buf_flags(bp) & B_READ) && !sd->isWritable()) {
		buf_seterror(bp, EROFS);
		buf_biodone(bp);
		return;
	}

	if (buf_map(bp, &vaddr) != 0) {
		buf_seterror(bp, ENOMEM);
		buf_biodone(bp);
		return;
	}

	if (buf_flags(bp) & B_READ)
		err = sd->readBlocks(base_sector + offset / SD_SECTOR_SIZE,
		    (uint32_t)(len / SD_SECTOR_SIZE), vaddr);
	else
		err = sd->writeBlocks(base_sector + offset / SD_SECTOR_SIZE,
		    (uint32_t)(len / SD_SECTOR_SIZE), vaddr);

	buf_unmap(bp);

	if (err) {
		buf_seterror(bp, -err);
	} else {
		buf_setresid(bp, 0);
	}

	buf_biodone(bp);
}

static int
sdioctl(dev_t dev, u_long cmd, caddr_t data, __unused int flag,
	struct proc *p)
{
	BCM2835SDHCI *sd = gSDHCI;
	uint32_t *u32p = (uint32_t *)data;
	uint64_t *u64p = (uint64_t *)data;
	uint32_t disk_minor = minor(dev);
	uint64_t base_sector, sector_count;
	uint32_t sector_size;
	int error;

	if (sd == NULL ||
	    !sd->getRegion(disk_minor, &base_sector, &sector_count,
	    &sector_size))
		return ENXIO;

	error = proc_suser(p);
	if (error)
		return error;

	switch (cmd) {
	case DKIOCGETMAXBLOCKCOUNTREAD:
		*u64p = 32;
		break;
	case DKIOCGETMAXBLOCKCOUNTWRITE:
		*u64p = 32;
		break;
	case DKIOCGETMAXBYTECOUNTREAD:
		*u64p = 32 * sector_size;
		break;
	case DKIOCGETMAXBYTECOUNTWRITE:
		*u64p = 32 * sector_size;
		break;
	case DKIOCGETMAXSEGMENTCOUNTREAD:
	case DKIOCGETMAXSEGMENTCOUNTWRITE:
		*u64p = 1;
		break;
	case DKIOCGETMAXSEGMENTBYTECOUNTREAD:
	case DKIOCGETMAXSEGMENTBYTECOUNTWRITE:
		*u64p = 32 * sector_size;
		break;
	case DKIOCGETMINSEGMENTALIGNMENTBYTECOUNT:
		*u64p = SD_SECTOR_SIZE;
		break;
	case DKIOCGETMAXSEGMENTADDRESSABLEBITCOUNT:
		*u64p = 32;
		break;
	case DKIOCGETBLOCKSIZE:
		*u32p = sector_size;
		break;
	case DKIOCSETBLOCKSIZE:
		if (*u32p < SD_SECTOR_SIZE ||
		    (*u32p & (*u32p - 1)) != 0 ||
		    *u32p > 65536)
			return EINVAL;
		if (!sd->setRegionSectorSize(disk_minor, *u32p))
			return ENXIO;
		sector_size = *u32p;
		break;
	case DKIOCGETBLOCKCOUNT32:
		*u32p = (uint32_t)((sector_count * SD_SECTOR_SIZE) /
		    sector_size);
		break;
	case DKIOCGETBLOCKCOUNT:
		*u64p = (sector_count * SD_SECTOR_SIZE) / sector_size;
		break;
	case DKIOCGETPHYSICALBLOCKSIZE:
		*u32p = SD_SECTOR_SIZE;
		break;
	case DKIOCGETCOMMANDPOOLSIZE:
		*u32p = 1;
		break;
	case DKIOCISWRITABLE:
		*u32p = sd->isWritable() ? 1 : 0;
		break;
	case DKIOCGETFEATURES:
		*u32p = 0;
		break;
	case DKIOCSYNCHRONIZECACHE:
		break;
	default:
		return ENOTTY;
	}

	return 0;
}

static int
sdpsize(dev_t dev)
{
	uint64_t base_sector, sector_count;
	uint32_t sector_size;

	if (gSDHCI == NULL ||
	    !gSDHCI->getRegion(minor(dev), &base_sector, &sector_count,
	    &sector_size))
		return -1;

	return (int)sector_size;
}

/*
 * MASTER.arm's pseudo-device hook.  By the time bsd_autoconf calls this, VFS
 * (and devfs) are initialised, so the block device can get its /dev/disk0 node.
 * The IOKit driver normally starts earlier, before devfs is ready, which is
 * why node creation is deferred to here.
 */
extern "C" int
bcm2835_sdhci_devfs_init(int count)
{
	int i;

	(void)count;

	for (i = 0; i < 200 && !gDriverStarted; i++)
		IOSleep(1);

	if (gSDHCI)
		gSDHCI->registerDevfsNode();

	return 0;
}
