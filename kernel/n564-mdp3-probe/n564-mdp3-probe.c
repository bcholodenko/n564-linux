// SPDX-License-Identifier: GPL-2.0-only
/*
 * n564-mdp3-probe: look at the MSM8909 MDP3 display engine the bootloader left
 * running, and test whether it can scan out a buffer Linux allocated.
 *
 *   insmod n564-mdp3-probe.ko              read only: print the DMA_P (scanout)
 *                                          and DSI video timing registers
 *   insmod n564-mdp3-probe.ko test=1       also: allocate a contiguous buffer
 *                                          (CMA), draw colour bars, point DMA_P
 *                                          at it for hold= seconds, restore
 *   insmod ... test=1 fmt=32               same with a 32-bit xRGB buffer
 *                                          (what a GPU renders), restoring the
 *                                          original format afterwards
 *   rmmod n564-mdp3-probe
 *
 * Results go to the kernel log (dmesg). Register offsets are from the public
 * lk/lk2nd sources (platform/msm8909/include/platform/iomap.h,
 * lk2nd/display/cont-splash/dma.c).
 */
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/platform_device.h>

#define MDP_BASE		0x1a00000
#define MDP_SIZE		0x100000

#define MDP_INTR_ENABLE		0x00020
#define MDP_INTR_CLEAR		0x00028
#define MDP_DISP_INTF_SEL	0x00038
#define MDP_INTR_STATUS		0x00054
#define MDP_HW_VERSION		0x00070		/* MDP3 downstream: MDP3_REG_HW_VERSION */
#define MDP_AUTOREFRESH_P	0x0034c
#define DMA_P_CONFIG		0x90000
#define DMA_P_SIZE		0x90004
#define DMA_P_BUF_ADDR		0x90008
#define DMA_P_BUF_Y_STRIDE	0x9000c
#define DMA_P_OUT_XY		0x90010
#define DSI_VIDEO_EN		0xf0000
#define DSI_VIDEO_HSYNC_CTL	0xf0004
#define DSI_VIDEO_VSYNC_PERIOD	0xf0008
#define DSI_VIDEO_VSYNC_PW	0xf000c
#define DSI_VIDEO_DISPLAY_HCTL	0xf0010
#define DSI_VIDEO_V_START	0xf0014
#define DSI_VIDEO_V_END		0xf0018

#define FMT_SHIFT		25		/* DMA_P_CONFIG[26:25] */
#define FMT_MASK		(3u << FMT_SHIFT)
#define FMT_RGB888		0
#define FMT_XRGB8888		2

#define EXPECTED_FB		0x83200000

static int test;
module_param(test, int, 0444);
MODULE_PARM_DESC(test, "1: scan out a Linux-allocated buffer for hold= seconds");
static int hold = 5;
module_param(hold, int, 0444);
MODULE_PARM_DESC(hold, "seconds to show the test buffer (1-30)");
static int fmt = 24;
module_param(fmt, int, 0444);
MODULE_PARM_DESC(fmt, "test buffer format: 24 (RGB888, as now) or 32 (xRGB8888)");

static void __iomem *mdp;
static struct platform_device *pdev;

static u32 rd(u32 off)
{
	return readl(mdp + off);
}

static void dump(void)
{
	u32 cfg = rd(DMA_P_CONFIG), size = rd(DMA_P_SIZE);
	static const char * const fmts[] = { "RGB888", "RGB565", "xRGB8888", "?" };
	/* OUT_SEL as numbered in Qualcomm's MDP3 driver (mdp3_dma.h) */
	static const char * const outs[] = { "memory (AHB)", "DSI cmd", "LCDC", "DSI video" };

	pr_info("n564-mdp3: hw version %#010x, intf sel %#x, autorefresh %#x\n",
		rd(MDP_HW_VERSION), rd(MDP_DISP_INTF_SEL), rd(MDP_AUTOREFRESH_P));
	pr_info("n564-mdp3: DMA_P config %#010x (format %s, out %s)\n", cfg,
		fmts[(cfg & FMT_MASK) >> FMT_SHIFT], outs[(cfg >> 19) & 3]);
	pr_info("n564-mdp3: DMA_P size %ux%u, out (%u,%u), stride %u, buffer %#010x%s\n",
		size & 0xffff, size >> 16, rd(DMA_P_OUT_XY) & 0xffff, rd(DMA_P_OUT_XY) >> 16,
		rd(DMA_P_BUF_Y_STRIDE), rd(DMA_P_BUF_ADDR),
		rd(DMA_P_BUF_ADDR) == EXPECTED_FB ? " (= the framebuffer's physical address)" : "");
	pr_info("n564-mdp3: DSI video en %#x hsync %#010x vsync period %u pw %u hctl %#010x vstart %u vend %u\n",
		rd(DSI_VIDEO_EN), rd(DSI_VIDEO_HSYNC_CTL), rd(DSI_VIDEO_VSYNC_PERIOD),
		rd(DSI_VIDEO_VSYNC_PW), rd(DSI_VIDEO_DISPLAY_HCTL), rd(DSI_VIDEO_V_START),
		rd(DSI_VIDEO_V_END));
	pr_info("n564-mdp3: interrupts enable %#010x status %#010x\n",
		rd(MDP_INTR_ENABLE), rd(MDP_INTR_STATUS));
}

/* status bits that change by themselves are the per-frame (vsync/done) ones */
static void watch_irqs(void)
{
	u32 seen_set = 0, prev = rd(MDP_INTR_STATUS), first = prev;
	int i;

	for (i = 0; i < 100; i++) {
		u32 s = rd(MDP_INTR_STATUS);

		seen_set |= s & ~prev;
		prev = s;
		usleep_range(2000, 2500);
	}
	pr_info("n564-mdp3: over 0.2 s, status %#010x -> %#010x, bits newly set %#010x "
		"(read only: nothing cleared)\n", first, prev, seen_set);
}

static void draw(u8 *buf, u32 w, u32 h, u32 stride, int bpp)
{
	/* eight vertical bars, a white border and a diagonal: easy to recognise */
	static const u8 bars[8][3] = {
		{ 255, 255, 255 }, { 255, 255, 0 }, { 0, 255, 255 }, { 0, 255, 0 },
		{ 255, 0, 255 }, { 255, 0, 0 }, { 0, 0, 255 }, { 0, 0, 0 },
	};
	u32 x, y;

	for (y = 0; y < h; y++) {
		u8 *row = buf + y * stride;

		for (x = 0; x < w; x++) {
			const u8 *c = bars[x * 8 / w];
			bool edge = x < 8 || y < 8 || x >= w - 8 || y >= h - 8 ||
				    abs((int)(x * h / w) - (int)y) < 4;
			u8 *p = row + x * (bpp / 8);

			p[0] = edge ? 255 : c[0];
			p[1] = edge ? 255 : c[1];
			p[2] = edge ? 255 : c[2];
			if (bpp == 32)
				p[3] = 255;
		}
	}
}

static int scanout_test(void)
{
	u32 cfg = rd(DMA_P_CONFIG), size = rd(DMA_P_SIZE);
	u32 old_addr = rd(DMA_P_BUF_ADDR), old_stride = rd(DMA_P_BUF_Y_STRIDE);
	u32 w = size & 0xffff, h = size >> 16, stride, bytes;
	int bpp = fmt == 32 ? 32 : 24;
	dma_addr_t dma;
	u8 *buf;

	if (((cfg & FMT_MASK) >> FMT_SHIFT) != FMT_RGB888 || w == 0 || h == 0 || !old_addr ||
	    (cfg >> 19 & 3) != 3 || !rd(DSI_VIDEO_EN)) {
		pr_err("n564-mdp3: not the expected RGB888 video-mode scanout; no test\n");
		return -EINVAL;
	}
	stride = w * bpp / 8;
	bytes = PAGE_ALIGN(stride * h);

	pdev = platform_device_register_simple("n564-mdp3-probe", -1, NULL, 0);
	if (IS_ERR(pdev))
		return PTR_ERR(pdev);
	dma_coerce_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(32));
	buf = dma_alloc_coherent(&pdev->dev, bytes, &dma, GFP_KERNEL);
	if (!buf) {
		pr_err("n564-mdp3: could not allocate %u contiguous bytes (CMA)\n", bytes);
		return -ENOMEM;
	}
	draw(buf, w, h, stride, bpp);
	wmb();

	pr_info("n564-mdp3: TEST %d-bit buffer at %pad (%u bytes, stride %u): showing for %d s\n",
		bpp, &dma, bytes, stride, hold);
	writel(stride, mdp + DMA_P_BUF_Y_STRIDE);
	if (bpp == 32)
		writel((cfg & ~FMT_MASK) | (FMT_XRGB8888 << FMT_SHIFT), mdp + DMA_P_CONFIG);
	writel((u32)dma, mdp + DMA_P_BUF_ADDR);
	msleep(200);
	pr_info("n564-mdp3: TEST after switching: buffer reg %#010x, stride %u, config %#010x\n",
		rd(DMA_P_BUF_ADDR), rd(DMA_P_BUF_Y_STRIDE), rd(DMA_P_CONFIG));
	watch_irqs();
	msleep(clamp(hold, 1, 30) * 1000 - 400);

	/* put everything back as the bootloader left it */
	writel(old_addr, mdp + DMA_P_BUF_ADDR);
	writel(old_stride, mdp + DMA_P_BUF_Y_STRIDE);
	writel(cfg, mdp + DMA_P_CONFIG);
	msleep(100);			/* let the engine finish reading the test buffer */
	dma_free_coherent(&pdev->dev, bytes, buf, dma);
	pr_info("n564-mdp3: TEST done, restored buffer %#010x stride %u config %#010x\n",
		rd(DMA_P_BUF_ADDR), rd(DMA_P_BUF_Y_STRIDE), rd(DMA_P_CONFIG));
	pr_info("n564-mdp3: did the screen show 8 colour bars with a white border and diagonal?\n");
	return 0;
}

static int __init probe_init(void)
{
	mdp = ioremap(MDP_BASE, MDP_SIZE);
	if (!mdp)
		return -ENOMEM;
	dump();
	watch_irqs();
	if (test)
		scanout_test();
	return 0;
}

static void __exit probe_exit(void)
{
	if (pdev)
		platform_device_unregister(pdev);
	iounmap(mdp);
}

module_init(probe_init);
module_exit(probe_exit);
MODULE_DESCRIPTION("MSM8909 MDP3 scanout probe for the MiTAC N564");
MODULE_LICENSE("GPL");
