// SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause
/* Clean-room Falcon SFP EEPROM bridge, from G5 §§3, 7.2, 7.3. */
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/firmware.h>
#include <linux/fs.h>
#include <linux/gpio/consumer.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/platform_device.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/delay.h>
#include <asm/cacheflush.h>
#include <asm/time.h>
#ifdef CONFIG_IFX_VPE_EXT
#include <asm/mipsmtregs.h>
#endif
#include "sfp_eeprom.h"

#ifdef CONFIG_IFX_VPE_EXT
extern uint32_t vpe1_get_load_addr(uint32_t flags);
extern uint32_t vpe1_get_max_mem(uint32_t flags);
extern int32_t vpe1_sw_start(void *addr, uint32_t tcmask, uint32_t flags);
extern int32_t vpe1_sw_stop(uint32_t flags);
#endif

#define SYS1_BIT 0x02000000u
#define SYS1_CLKS 0x00
#define SYS1_CLKEN 0x04
#define SYS1_CLKCLR 0x08
#define SYS1_ACTS 0x20
#define SYS1_ACT 0x24
#define SYS1_DEACT 0x28

struct sfp_bridge {
	struct sfp_eeprom_shared *mem;
	struct gpio_desc *sda, *scl, *mod_def, *wp;
	void __iomem *sys1;
	dev_t devno;
	struct cdev cdev;
	struct class *class;
	struct device *dev[2];
	bool vpe_running, sys1_active;
};
static struct sfp_bridge *bridge;
/* Fixed KSEG0 mailbox; valid even if the bridge goes away under an open fd. */
static struct sfp_eeprom_shared *const shared_mem =
	(struct sfp_eeprom_shared *)(uintptr_t)SFP_EEPROM_SHARED_KSEG0;
static DEFINE_MUTEX(io_lock);
static u8 io_buf[SFP_EEPROM_BOUNCE_SIZE];

static const u32 cmds[] = {
	SFP_EEPROM_IOC_SET_DATA, SFP_EEPROM_IOC_GET_DATA,
	SFP_EEPROM_IOC_SET_ADDR, SFP_EEPROM_IOC_GET_ADDR,
	SFP_EEPROM_IOC_WP_ON, SFP_EEPROM_IOC_WP_OFF,
	SFP_EEPROM_IOC_WR_SEEN, SFP_EEPROM_IOC_RD_SEEN,
	SFP_EEPROM_IOC_CURRENT, SFP_EEPROM_IOC_SET_WP,
	SFP_EEPROM_IOC_GET_WP, SFP_EEPROM_IOC_MASKED,
	SFP_EEPROM_IOC_PROCESSING,
};
static const u16 size_out[] = { 260, 4, 1, 0, 4, 4, 4, 4, 0, 260, 4, 4, 1 };
static const u16 size_in[] = { 0, 260, 0, 1, 0, 0, 260, 260, 0, 0, 260, 0, 0 };

static int sfp_open(struct inode *inode, struct file *file)
{
	unsigned int n = iminor(inode);

	if (n >= SFP_EEPROM_NDEV || !bridge || !bridge->mem)
		return -ENODEV;
	file->private_data = &bridge->mem->inst[n];
	return 0;
}

static ssize_t sfp_read(struct file *file, char __user *buf, size_t n, loff_t *pos)
{
	struct sfp_eeprom_inst *inst = file->private_data;

	return simple_read_from_buffer(buf, n, pos, inst->data, 256);
}

static ssize_t sfp_write(struct file *file, const char __user *buf, size_t n,
			 loff_t *pos)
{
	struct sfp_eeprom_inst *inst = file->private_data;

	return simple_write_to_buffer(inst->data, 256, pos, buf, n);
}

static __poll_t sfp_poll(struct file *file, poll_table *wait)
{
	struct sfp_eeprom_inst *inst = file->private_data;
	unsigned int i;

	for (i = 0; i < 32; i++)
		if (READ_ONCE(inst->wr_seen[i]) || READ_ONCE(inst->rd_seen[i]))
			return EPOLLIN;
	return 0;
}

static int block_range(u8 *buf, unsigned int *off, unsigned int *len)
{
	*len = sfp_eeprom_be16_load(buf);
	*off = sfp_eeprom_be16_load(buf + 2);
	return *off + *len >= 257 ? SFP_EEPROM_ST_RANGE : 0;
}

static int sfp_handler(struct sfp_eeprom_inst *inst, unsigned int nr, u8 *buf)
{
	unsigned int off, len, i;
	u8 *seen;

	switch (nr) {
	case 0: case 1: case 4: case 5: case 6: case 7:
	case 9: case 10:
		if (block_range(buf, &off, &len))
			return SFP_EEPROM_ST_RANGE;
		for (i = 0; i < len; i++) {
			switch (nr) {
			case 0: inst->data[off + i] = buf[4 + i]; break;
			case 1: buf[4 + i] = inst->data[off + i]; break;
			case 4: inst->wp[off + i] = 0xff; break;
			case 5: inst->wp[off + i] = 0; break;
			case 6: case 7:
				seen = nr == 6 ? inst->wr_seen : inst->rd_seen;
				buf[4 + i] = sfp_eeprom_seen_test(seen, off + i);
				sfp_eeprom_seen_clear(seen, off + i);
				break;
			case 9: inst->wp[off + i] = buf[4 + i]; break;
			case 10: buf[4 + i] = inst->wp[off + i]; break;
			}
		}
		return 0;
	case 2: inst->addr = buf[0]; return 0;
	case 3: buf[0] = inst->addr; return 0;
	case 8: return 0;
	case 11:
		off = sfp_eeprom_be16_load(buf);
		if (off >= 256)
			return SFP_EEPROM_ST_RANGE;
		inst->data[off] = (inst->data[off] & ~buf[3]) |
					(buf[2] & buf[3]);
		return 0;
	case 12:
		WRITE_ONCE(shared_mem->processing_enable, !!buf[0]);
		return 0;
	}
	return -EIO;
}

static long sfp_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct sfp_eeprom_ioc_hdr hdr;
	void __user *uarg = (void __user *)arg;
	void __user *data;
	unsigned int nr = cmd & 0xff, n;
	int ret = 0;

	if (((cmd >> 16) & 0x1fff) >= SFP_EEPROM_IOC_MAXSIZE)
		return -EINVAL;
	if (((cmd >> 8) & 0xff) != SFP_EEPROM_IOC_TYPE ||
	    nr >= SFP_EEPROM_NR_COUNT || (cmds[nr] & 0xff) != nr)
		return -EIO;
	if (copy_from_user(&hdr, uarg, sizeof(hdr)))
		return -EFAULT;
	data = (void __user *)(uintptr_t)hdr.buf;
	mutex_lock(&io_lock);
	/* The factory bounce was never cleared; clearing it only removes
	 * stale bytes from a previous call when the caller sends less. */
	memset(io_buf, 0, sizeof(io_buf));
	if (cmds[nr] & SFP_EEPROM_IOC_WRITE_BIT) {
		n = min_t(unsigned int, hdr.length, size_out[nr]);
		/* F4: an inaccessible buffer is an error, never run the handler
		 * with zeros (nr 12 would stop the bus). */
		if (!access_ok(data, n) || copy_from_user(io_buf, data, n)) {
			ret = -EFAULT;
			goto out;
		}
	}
	hdr.status = sfp_handler(file->private_data, nr, io_buf);
	if (cmds[nr] & SFP_EEPROM_IOC_READ_BIT) {
		n = size_in[nr];
		if (copy_to_user(data, io_buf, n)) {
			ret = -EFAULT;
			goto out;
		}
		hdr.length = n;
	} else {
		hdr.length = 0;
	}
	if (copy_to_user(uarg, &hdr, sizeof(hdr)))
		ret = -EFAULT;
 out:
	mutex_unlock(&io_lock);
	return ret;
}

static const struct file_operations sfp_fops = {
	.owner = THIS_MODULE,
	.open = sfp_open,
	.read = sfp_read,
	.write = sfp_write,
	.poll = sfp_poll,
	.unlocked_ioctl = sfp_ioctl,
};

/*
 * Same strobe as sysctl_activate() in falcon/sysctrl.c: CLKEN+ACT, then
 * the bit in ACTS. 0x02000000 is MPS (bit 25). __raw_* and not
 * readl/writel: this kernel is big-endian with CONFIG_SWAP_IO_SPACE, so
 * the swapped mask is bit 1. Bits 0-3 of CLKEN are unused (EBU is bit 4),
 * ACTS never sets, and the probe returned -ETIMEDOUT (-145) here, before
 * request_firmware or vpe1_sw_start.
 */
static int sys1_set(struct sfp_bridge *b, struct device *dev, bool on)
{
	unsigned int i;
	u32 acts = 0, clks;

	__raw_writel(SYS1_BIT, b->sys1 + (on ? SYS1_CLKEN : SYS1_CLKCLR));
	__raw_writel(SYS1_BIT, b->sys1 + (on ? SYS1_ACT : SYS1_DEACT));
	for (i = 0; i < 1000000; i++) {
		acts = __raw_readl(b->sys1 + SYS1_ACTS);
		if (!!(acts & SYS1_BIT) == on)
			return 0;
	}
	clks = __raw_readl(b->sys1 + SYS1_CLKS);
	dev_err(dev,
		"probe stop: SYS1 MPS bit 25 did not %s (CLKS=%08x ACTS=%08x)\n",
		on ? "activate" : "deactivate", clks, acts);
	return -ETIMEDOUT;
}

#ifdef CONFIG_IFX_VPE_EXT
/*
 * G5 §7.3 step 11 / §10.7: CP0 of the CURRENT VPE (VPE0), plain mfc0/mtc0,
 * before vpe1_sw_start().  VPEConf0 bit 16 cleared, VPEOpt bit 11 set.
 * The spec writes the config-state bit as "MVPControl |= 8"; MVPControl
 * bit 3 is reserved on the 34K and the architectural VPC is bit 1, which
 * is also what vpe_run() sets.  VPC (needed to write VPEConf0) is used
 * instead, bracketed by dvpe/dmt and released again; vpe_run() sets it on
 * its own.  See PORT_NOTES.md (risks).
 */
static void vpe0_cp0_setup(void)
{
	unsigned long flags;
	unsigned int vpeflags, dmt_flag, val;

	local_irq_save(flags);
	dmt_flag = dmt();
	vpeflags = dvpe();
	set_c0_mvpcontrol(MVPCONTROL_VPC);
	ehb();
	val = read_c0_vpeconf0();
	write_c0_vpeconf0(val & ~0x00010000u);
	ehb();
	val = read_c0_vpeopt();
	write_c0_vpeopt(val | 0x800u);
	ehb();
	clear_c0_mvpcontrol(MVPCONTROL_VPC);
	ehb();
	evpe(vpeflags);
	emt(dmt_flag);
	local_irq_restore(flags);
}

static int sfp_fixup(void *image, size_t size, u32 load_addr)
{
	u32 *words = image;
	size_t i, count = size / sizeof(*words);

	for (i = 0; i + 2 < count; i++) {
		u32 n, gp_off, j;

		if (words[i] != 0xC0DAFEEDu)
			continue;
		n = words[i + 1];
		gp_off = words[i + 2];
		if (n < 2 || gp_off > size || (gp_off & 3) ||
		    (size - gp_off) / 4 < n)
			return -EINVAL;
		words[i] = load_addr + gp_off;
		for (j = 0; j < n - 2; j++)
			words[gp_off / 4 + 2 + j] += load_addr;
		return 0;
	}
	return -EINVAL;
}

/*
 * TC of VPE1 with maxtcs=1. tclimit is that index inside the kernel and is
 * not exported, so the dump targets TC1, the same TC vpe_module_init hands
 * to get_vpe(). TCRESTART is the restart PC only while the TC is halted.
 * If H was clear, set it for the read and write the previous TCHalt back
 * before dropping VPC. vpe1_sw_start()'s failure path does not stop the
 * TC; leaving H set freezes whoever was running, and the next vpe_run()
 * still reports it active. An already-halted TC is not written.
 */
static void sfp_log_vpe_state(struct device *dev, u32 load_addr)
{
	unsigned long flags;
	unsigned int vpeflags, dmt_flag;
	struct sfp_tc_sample plan;
	u32 tcstatus, tchalt, tcbind, tcrestart, vpeconf0, status, ebase, epc;
	u32 insn = 0;
	const int tc = 1;
	unsigned int rnst;

	if (load_addr)
		insn = *(volatile u32 *)(uintptr_t)load_addr;

	local_irq_save(flags);
	dmt_flag = dmt();
	vpeflags = dvpe();
	set_c0_mvpcontrol(MVPCONTROL_VPC);
	ehb();
	settc(tc);
	tchalt = read_tc_c0_tchalt();
	sfp_tc_sample_plan(tchalt, &plan);
	if (plan.action == SFP_TC_SAMPLE_HALT) {
		write_tc_c0_tchalt(plan.halt_value);
		ehb();
	}
	tcstatus = read_tc_c0_tcstatus();
	tcbind = read_tc_c0_tcbind();
	tcrestart = read_tc_c0_tcrestart();
	vpeconf0 = read_vpe_c0_vpeconf0();
	status = read_vpe_c0_status();
	ebase = read_vpe_c0_ebase();
	epc = read_vpe_c0_epc();
	if (plan.action == SFP_TC_SAMPLE_HALT) {
		write_tc_c0_tchalt(plan.restore);
		ehb();
	}
	clear_c0_mvpcontrol(MVPCONTROL_VPC);
	ehb();
	evpe(vpeflags);
	emt(dmt_flag);
	local_irq_restore(flags);

	rnst = (tcstatus & TCSTATUS_RNST) >> TCSTATUS_RNST_SHIFT;
	dev_err(dev,
		"probe stop: TC%d tcstatus=%08x rnst=%u tchalt=%08x tcbind=%08x tcrestart=%08x vpeconf0=%08x status=%08x ebase=%08x epc=%08x image[0]=%08x%s\n",
		tc, tcstatus, rnst, tchalt, tcbind, tcrestart, vpeconf0, status,
		ebase, epc, insn,
		plan.action == SFP_TC_SAMPLE_HALT ?
			" (halted to read PC, then resumed)" : " (already halted)");
}

static void sfp_log_mailbox(struct device *dev, struct sfp_eeprom_shared *mem)
{
	dev_err(dev,
		"probe stop: mailbox tag0=%u tag1=%u addr0=0x%02x addr1=0x%02x scl_to=%u sda=%u scl=%u proc=%u\n",
		READ_ONCE(mem->inst[0].tag), READ_ONCE(mem->inst[1].tag),
		READ_ONCE(mem->inst[0].addr), READ_ONCE(mem->inst[1].addr),
		READ_ONCE(mem->scl_to_units), READ_ONCE(mem->sda_gpio),
		READ_ONCE(mem->scl_gpio), READ_ONCE(mem->processing_enable));
}

static int sfp_start_vpe(struct sfp_bridge *b, struct device *dev)
{
	const struct firmware *fw;
	u32 addr = vpe1_get_load_addr(0);
	int ret, i;

	if (addr != SFP_EEPROM_VPE_LOAD ||
	    vpe1_get_max_mem(0) < SFP_EEPROM_VPE_MEM) {
		dev_err(dev, "need \"maxvpes=1 maxtcs=1 vpe1_load_addr=0x%08x vpe1_mem=1M\" on the kernel command line (got load 0x%08x, max 0x%x)\n",
			SFP_EEPROM_VPE_LOAD, addr, vpe1_get_max_mem(0));
		return -EINVAL;
	}
	ret = request_firmware(&fw, SFP_EEPROM_FW_NAME, dev);
	if (ret)
		return ret;
	/* Before the copy. Past 128 KiB the bytes land on ramoops. */
	if (!sfp_eeprom_vpe_copy_ok(fw->size, vpe1_get_max_mem(0))) {
		dev_err(dev, "firmware too large (%zu bytes, max %u)\n",
			fw->size, SFP_EEPROM_VPE_IMAGE_MAX);
		ret = -EFBIG;
		goto done;
	}
	dev_info(dev, "vpe code <%s> with size <%zu bytes> loaded\n",
		 SFP_EEPROM_FW_NAME, fw->size);
	memcpy((void *)(uintptr_t)addr, fw->data, fw->size);
	ret = sfp_fixup((void *)(uintptr_t)addr, fw->size, addr);
	if (ret) {
		dev_err(dev, "no 0xC0DAFEED fixup descriptor in firmware\n");
		goto done;
	}
	flush_icache_range(addr, addr + fw->size);
	vpe0_cp0_setup();
	ret = vpe1_sw_start((void *)(uintptr_t)addr, 0, 0);
	if (ret) {
		dev_err(dev, "probe stop: vpe start failed (%d): the kernel needs \"maxvpes=1 maxtcs=1\" (VPE loader creates no VPE1 without them) besides vpe1_load_addr/vpe1_mem\n",
			ret);
		sfp_log_vpe_state(dev, addr);
		sfp_log_mailbox(dev, b->mem);
		ret = -EIO;
		goto done;
	}
	b->vpe_running = true;
	/* The firmware sets inst[1].tag = 1 in data_init; wait up to 100 ms. */
	for (i = 0; i < 100 && READ_ONCE(b->mem->inst[1].tag) != 1; i++)
		msleep(1);
	if (READ_ONCE(b->mem->inst[1].tag) != 1) {
		dev_err(dev, "probe stop: VPE1 firmware did not come up (no tag after 100 ms)\n");
		sfp_log_vpe_state(dev, addr);
		sfp_log_mailbox(dev, b->mem);
		vpe1_sw_stop(0);
		b->vpe_running = false;
		ret = -EIO;
	} else {
		dev_info(dev, "VPE1 up, inst1.tag=1 (%d ms)\n", i);
	}
 done:
	release_firmware(fw);
	return ret;
}
#else
static int sfp_start_vpe(struct sfp_bridge *b, struct device *dev)
{
	/* PORT-TODO: enable CONFIG_MIPS_VPE_LOADER + CONFIG_IFX_VPE_EXT. */
	dev_err(dev, "kernel lacks CONFIG_IFX_VPE_EXT (see openwrt-patches/0004)\n");
	return -EOPNOTSUPP;
}
#endif

static int sfp_probe(struct platform_device *pdev)
{
	struct sfp_bridge *b;
	struct device_node *np;
	int ret, i;

	if (bridge)
		return -EBUSY;
	b = devm_kzalloc(&pdev->dev, sizeof(*b), GFP_KERNEL);
	if (!b)
		return -ENOMEM;
	b->sda = devm_gpiod_get(&pdev->dev, "sda", GPIOD_IN);
	if (IS_ERR(b->sda)) {
		dev_err(&pdev->dev, "sfp_probe: sda gpio failed (%ld)\n", PTR_ERR(b->sda));
		return PTR_ERR(b->sda);
	}
	b->scl = devm_gpiod_get(&pdev->dev, "scl", GPIOD_IN);
	if (IS_ERR(b->scl)) {
		dev_err(&pdev->dev, "sfp_probe: scl gpio failed (%ld)\n", PTR_ERR(b->scl));
		return PTR_ERR(b->scl);
	}
	/* Optional on Nokia G-010S-P when ASC0 UART shares gpio-32. */
	b->mod_def = devm_gpiod_get_optional(&pdev->dev, "mod-def", GPIOD_OUT_LOW);
	if (IS_ERR(b->mod_def)) {
		dev_err(&pdev->dev, "sfp_probe: mod-def gpio failed (%ld)\n", PTR_ERR(b->mod_def));
		return PTR_ERR(b->mod_def);
	}
	/* Nokia G-010S-P claims gpio-34 as output HIGH (stock mod_sfp_i2c.ko behavior). */
	b->wp = devm_gpiod_get_optional(&pdev->dev, "wp", GPIOD_OUT_HIGH);
	if (IS_ERR(b->wp)) {
		dev_err(&pdev->dev, "sfp_probe: wp gpio failed (%ld)\n", PTR_ERR(b->wp));
		return PTR_ERR(b->wp);
	}
	/* The VPE1 image does pin % 32 against bank 1 hard-wired. */
	if (desc_to_gpio(b->sda) != 39 || desc_to_gpio(b->scl) != 40) {
		dev_err(&pdev->dev, "sda/scl must be gpio 39/40 (got %d/%d)\n",
			desc_to_gpio(b->sda), desc_to_gpio(b->scl));
		return -EINVAL;
	}
	dev_notice(&pdev->dev, "sfp_probe: gpios ok\n");
	np = of_find_compatible_node(NULL, NULL, "lantiq,sys1-falcon");
	if (!np)
		return -ENODEV;
	b->sys1 = of_iomap(np, 0);
	of_node_put(np);
	if (!b->sys1)
		return -ENOMEM;
	ret = sys1_set(b, &pdev->dev, true);
	if (ret) goto unmap;
	b->sys1_active = true;
	dev_notice(&pdev->dev, "sfp_probe: sys1 MPS active\n");
	b->mem = (void *)(uintptr_t)SFP_EEPROM_SHARED_KSEG0;
	memset(b->mem, 0, SFP_EEPROM_SHARED_SIZE);
	b->mem->sda_gpio = 39;
	b->mem->scl_gpio = 40;
	/* SCL wait timeout for the VPE1 engine: about 8 ms of CP0 Count. */
	if (mips_hpt_frequency)
		b->mem->scl_to_units = clamp_t(u32,
			(mips_hpt_frequency / 125) >> 10, 1, 0xffff);
	ret = alloc_chrdev_region(&b->devno, 0, 2, SFP_EEPROM_CHRDEV_NAME);
	if (ret) goto deactivate;
	cdev_init(&b->cdev, &sfp_fops);
	b->cdev.owner = THIS_MODULE;
	ret = cdev_add(&b->cdev, b->devno, 2);
	if (ret) goto unregister;
	b->class = class_create(SFP_EEPROM_CLASS_NAME);
	if (IS_ERR(b->class)) { ret = PTR_ERR(b->class); goto del_cdev; }
	for (i = 0; i < 2; i++) {
		b->dev[i] = device_create(b->class, &pdev->dev,
			MKDEV(MAJOR(b->devno), i), NULL, "sfp_eeprom%d", i);
		if (IS_ERR(b->dev[i])) { ret = PTR_ERR(b->dev[i]); goto destroy_dev; }
	}
	bridge = b;
	dev_notice(&pdev->dev, "sfp_probe: mailbox ready, starting VPE1\n");
	ret = sfp_start_vpe(b, &pdev->dev);
	if (ret) { bridge = NULL; goto destroy_dev; }
	platform_set_drvdata(pdev, b);
	/* Only now can the EEPROM be served: announce the module (F3b/M4). */
	if (b->mod_def)
		gpiod_set_value(b->mod_def, 1);
	dev_notice(&pdev->dev, "sfp_probe: ok\n");
	return 0;
 destroy_dev:
	while (i-- > 0) device_destroy(b->class, MKDEV(MAJOR(b->devno), i));
	class_destroy(b->class);
 del_cdev:
	cdev_del(&b->cdev);
 unregister:
	unregister_chrdev_region(b->devno, 2);
 deactivate:
	if (b->sys1_active) {
		sys1_set(b, &pdev->dev, false);
		b->sys1_active = false;
	}
 unmap:
	iounmap(b->sys1);
	return ret;
}

static void sfp_remove(struct platform_device *pdev)
{
	struct sfp_bridge *b = platform_get_drvdata(pdev);
	int i;

	if (b->mod_def)
		gpiod_set_value(b->mod_def, 0);
	WRITE_ONCE(b->mem->processing_enable, 0);
#ifdef CONFIG_IFX_VPE_EXT
	if (b->vpe_running)
		vpe1_sw_stop(0);
#endif
	/* A stopped VPE1 cannot release the bus: leave both lines as inputs. */
	gpiod_direction_input(b->sda);
	gpiod_direction_input(b->scl);
	if (b->sys1_active)
		sys1_set(b, &pdev->dev, false);
	for (i = 0; i < 2; i++)
		device_destroy(b->class, MKDEV(MAJOR(b->devno), i));
	class_destroy(b->class);
	cdev_del(&b->cdev);
	unregister_chrdev_region(b->devno, 2);
	iounmap(b->sys1);
	bridge = NULL;
}

static const struct of_device_id sfp_of_match[] = {
	{ .compatible = "lantiq,falcon-sfp-i2c" },
	{ }
};
MODULE_DEVICE_TABLE(of, sfp_of_match);
static struct platform_driver sfp_driver = {
	.probe = sfp_probe,
	.remove = sfp_remove,
	.driver = { .name = "gpon-sfp-eeprom", .of_match_table = sfp_of_match },
};
module_platform_driver(sfp_driver);
MODULE_LICENSE("Dual BSD/GPL");
MODULE_DESCRIPTION("Falcon SFP EEPROM VPE1 bridge");
