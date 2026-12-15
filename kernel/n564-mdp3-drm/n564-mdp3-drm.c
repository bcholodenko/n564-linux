// SPDX-License-Identifier: GPL-2.0-only
/*
 * n564-mdp3-drm: a small KMS driver for the MSM8909 MDP3 display engine as
 * the bootloader left it running (MiTAC N564).
 *
 * The panel, the DSI link and the video timing stay exactly as the bootloader
 * set them up; Linux has no driver for those. This driver only takes over the
 * DMA_P scanout: it offers one fixed mode, allocates framebuffers in
 * contiguous memory (CMA) and flips by writing the scanout address, which the
 * engine picks up at the start of the next frame. Unlike simpledrm there is
 * no per-frame copy, and flips are tied to the frame start interrupt
 * (MDP3 "LCDC start of frame", also used for DSI video; GIC SPI 72, status
 * at 0x24, 60 Hz measured), with a timer fallback if that interrupt is silent.
 *
 * On load it takes the display's clocks from the simple-framebuffer node,
 * then removes simpledrm. On unload it points the engine back at the
 * bootloader's framebuffer (whose contents are then stale until reboot).
 *
 * Tested on: MSM8909 MDP 3.5.6 (hw version 0x03050306), 600x1024 DSI video.
 * Register layout from the public lk/lk2nd sources and Qualcomm's GPL MDP3
 * driver: DMA_P at 0x90000, interrupts at 0x20/0x28/0x54.
 */
#include <linux/aperture.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_clk.h>
#include <linux/of_irq.h>
#include <linux/platform_device.h>

#include <drm/clients/drm_client_setup.h>
#include <drm/drm_atomic_helper.h>
#include <drm/drm_damage_helper.h>
#include <drm/drm_drv.h>
#include <drm/drm_fb_dma_helper.h>
#include <drm/drm_fbdev_dma.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_framebuffer.h>
#include <drm/drm_gem_atomic_helper.h>
#include <drm/drm_gem_dma_helper.h>
#include <drm/drm_gem_framebuffer_helper.h>
#include <drm/drm_managed.h>
#include <drm/drm_probe_helper.h>
#include <drm/drm_simple_kms_helper.h>
#include <drm/drm_vblank.h>

#define MDP_BASE		0x1a00000
#define MDP_SIZE		0x100000
#define MDP_IRQ_SPI		72		/* downstream msm8909-mdss: <0 72 0> */

#define MDP_INTR_ENABLE		0x00020
#define MDP_INTR_CLEAR		0x00028
#define MDP_INTR_STATUS		0x00024		/* measured: 0xc000 at each frame (lk's 0x54 reads 0) */
#define INTR_DMA_P_DONE		BIT(14)
#define INTR_START_OF_FRAME	BIT(15)

#define DMA_P_CONFIG		0x90000
#define DMA_P_SIZE		0x90004
#define DMA_P_BUF_ADDR		0x90008
#define DMA_P_BUF_Y_STRIDE	0x9000c
#define FMT_SHIFT		25
#define FMT_MASK		(3u << FMT_SHIFT)
#define FMT_RGB888		0u
#define FMT_XRGB8888		2u
#define DSI_VIDEO_EN		0xf0000
#define DSI_VIDEO_HSYNC_CTL	0xf0004
#define DSI_VIDEO_VSYNC_PERIOD	0xf0008

#define DRIVER_NAME		"n564-mdp3"

/*
 * Mesa picks its "kmsro" path (scanout buffers from this device, rendering on
 * the Adreno through freedreno) only for display drivers it knows by name.
 * drm_name=mxsfb-drm (set in /etc/modprobe.d/n564-display.conf) reports a
 * name from that list; nothing else depends on it.
 */
static char *drm_name = "n564-mdp3";
module_param(drm_name, charp, 0444);
MODULE_PARM_DESC(drm_name, "DRM driver name to report (for Mesa's kmsro list, e.g. mxsfb-drm)");

static int use_irq = 1;
module_param(use_irq, int, 0444);
MODULE_PARM_DESC(use_irq, "1: frame start interrupt for vblank (falls back to a timer if silent), 0: timer");

struct n564 {
	struct drm_device drm;
	struct drm_simple_display_pipe pipe;
	struct drm_connector connector;
	struct drm_display_mode mode;
	void __iomem *mdp;
	struct clk *clks[16];
	int nclks;
	int irq;
	bool irq_vblank;
	atomic_t irq_count;
	u32 boot_addr, boot_stride, boot_cfg;
};

static struct platform_device *n564_pdev;

static inline struct n564 *to_n564(struct drm_device *drm)
{
	return container_of(drm, struct n564, drm);
}

static u32 rd(struct n564 *p, u32 off)
{
	return readl(p->mdp + off);
}

static void wr(struct n564 *p, u32 off, u32 v)
{
	writel(v, p->mdp + off);
}

/* ---- connector: the one fixed mode the bootloader set up ---------------- */

static int n564_get_modes(struct drm_connector *connector)
{
	struct n564 *p = to_n564(connector->dev);

	return drm_connector_helper_get_modes_fixed(connector, &p->mode);
}

static const struct drm_connector_helper_funcs n564_connector_helpers = {
	.get_modes = n564_get_modes,
};

static const struct drm_connector_funcs n564_connector_funcs = {
	.reset = drm_atomic_helper_connector_reset,
	.fill_modes = drm_helper_probe_single_connector_modes,
	.destroy = drm_connector_cleanup,
	.atomic_duplicate_state = drm_atomic_helper_connector_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_connector_destroy_state,
};

/* ---- pipe ---------------------------------------------------------------- */

static const u32 n564_formats[] = {
	DRM_FORMAT_XRGB8888,	/* MDP xRGB8888: bytes B, G, R, x (measured) */
	DRM_FORMAT_RGB888,	/* MDP RGB888: bytes B, G, R */
};

static enum drm_mode_status n564_mode_valid(struct drm_simple_display_pipe *pipe,
					    const struct drm_display_mode *mode)
{
	struct n564 *p = to_n564(pipe->crtc.dev);

	if (mode->hdisplay != p->mode.hdisplay || mode->vdisplay != p->mode.vdisplay)
		return MODE_BAD;
	return MODE_OK;
}

static int n564_check(struct drm_simple_display_pipe *pipe,
		      struct drm_plane_state *plane_state,
		      struct drm_crtc_state *crtc_state)
{
	struct drm_framebuffer *fb = plane_state->fb;

	if (!fb)
		return 0;
	/* full screen only: the engine scans one buffer, no scaling or offset */
	if (plane_state->crtc_x || plane_state->crtc_y ||
	    plane_state->crtc_w != fb->width || plane_state->crtc_h != fb->height ||
	    fb->width != crtc_state->mode.hdisplay || fb->height != crtc_state->mode.vdisplay)
		return -EINVAL;
	return 0;
}

static void n564_scanout(struct n564 *p, struct drm_plane_state *state)
{
	struct drm_framebuffer *fb = state->fb;
	dma_addr_t addr = drm_fb_dma_get_gem_addr(fb, state, 0);
	u32 fmt = fb->format->format == DRM_FORMAT_RGB888 ? FMT_RGB888 : FMT_XRGB8888;
	u32 cfg = (rd(p, DMA_P_CONFIG) & ~FMT_MASK) | (fmt << FMT_SHIFT);

	/* latched by the engine at the start of the next frame */
	wr(p, DMA_P_BUF_Y_STRIDE, fb->pitches[0]);
	wr(p, DMA_P_CONFIG, cfg);
	wr(p, DMA_P_BUF_ADDR, (u32)addr);
}

static void n564_enable(struct drm_simple_display_pipe *pipe,
			struct drm_crtc_state *crtc_state,
			struct drm_plane_state *plane_state)
{
	struct n564 *p = to_n564(pipe->crtc.dev);

	if (plane_state->fb)
		n564_scanout(p, plane_state);
	drm_crtc_vblank_on(&pipe->crtc);
}

static void n564_disable(struct drm_simple_display_pipe *pipe)
{
	/* the panel cannot be switched off without a DSI driver: keep scanning */
	drm_crtc_vblank_off(&pipe->crtc);
}

static void n564_update(struct drm_simple_display_pipe *pipe,
			struct drm_plane_state *old_state)
{
	struct n564 *p = to_n564(pipe->crtc.dev);
	struct drm_plane_state *state = pipe->plane.state;
	struct drm_crtc *crtc = &pipe->crtc;
	struct drm_pending_vblank_event *event;
	unsigned long flags;

	if (state->fb) {
		/* buffers are cached (map_noncoherent): write back the damage */
		drm_fb_dma_sync_non_coherent(&p->drm, old_state, state);
		if (state->fb != old_state->fb || state->fb->format != old_state->fb->format)
			n564_scanout(p, state);
	}

	event = crtc->state->event;
	if (event) {
		crtc->state->event = NULL;
		spin_lock_irqsave(&crtc->dev->event_lock, flags);
		if (crtc->state->active && drm_crtc_vblank_get(crtc) == 0)
			drm_crtc_arm_vblank_event(crtc, event);
		else
			drm_crtc_send_vblank_event(crtc, event);
		spin_unlock_irqrestore(&crtc->dev->event_lock, flags);
	}
}

static int n564_enable_vblank(struct drm_simple_display_pipe *pipe)
{
	struct n564 *p = to_n564(pipe->crtc.dev);

	if (!p->irq_vblank)
		return drm_crtc_vblank_start_timer(&pipe->crtc);
	wr(p, MDP_INTR_CLEAR, INTR_START_OF_FRAME);
	wr(p, MDP_INTR_ENABLE, rd(p, MDP_INTR_ENABLE) | INTR_START_OF_FRAME);
	return 0;
}

static void n564_disable_vblank(struct drm_simple_display_pipe *pipe)
{
	struct n564 *p = to_n564(pipe->crtc.dev);

	if (!p->irq_vblank) {
		drm_crtc_vblank_cancel_timer(&pipe->crtc);
		return;
	}
	wr(p, MDP_INTR_ENABLE, rd(p, MDP_INTR_ENABLE) & ~INTR_START_OF_FRAME);
}

static const struct drm_simple_display_pipe_funcs n564_pipe_funcs = {
	.mode_valid = n564_mode_valid,
	.check = n564_check,
	.enable = n564_enable,
	.disable = n564_disable,
	.update = n564_update,
	.enable_vblank = n564_enable_vblank,
	.disable_vblank = n564_disable_vblank,
};

static irqreturn_t n564_irq(int irq, void *data)
{
	struct n564 *p = data;
	u32 status = rd(p, MDP_INTR_STATUS);

	atomic_inc(&p->irq_count);
	if (!status) {
		/* never leave a level interrupt asserted: drop what we enabled */
		wr(p, MDP_INTR_CLEAR, rd(p, MDP_INTR_ENABLE));
		return IRQ_NONE;
	}
	wr(p, MDP_INTR_CLEAR, status);
	if ((status & INTR_START_OF_FRAME) && p->irq_vblank)
		drm_crtc_handle_vblank(&p->pipe.crtc);
	return IRQ_HANDLED;
}

/* ---- GEM: contiguous, CPU-cached buffers (pixman renders with reads) ------ */

static struct drm_gem_object *n564_gem_create_object(struct drm_device *drm, size_t size)
{
	struct drm_gem_dma_object *obj = kzalloc(sizeof(*obj), GFP_KERNEL);

	if (!obj)
		return ERR_PTR(-ENOMEM);
	obj->map_noncoherent = true;
	return &obj->base;
}

DEFINE_DRM_GEM_DMA_FOPS(n564_fops);

static struct drm_driver n564_driver = {
	.driver_features = DRIVER_GEM | DRIVER_MODESET | DRIVER_ATOMIC,
	.name = DRIVER_NAME,
	.desc = "MSM8909 MDP3 scanout (bootloader display) for the MiTAC N564",
	.major = 1,
	.minor = 0,
	.fops = &n564_fops,
	.gem_create_object = n564_gem_create_object,
	DRM_GEM_DMA_DRIVER_OPS,
	DRM_FBDEV_DMA_DRIVER_OPS,
};

static const struct drm_mode_config_funcs n564_mode_config_funcs = {
	.fb_create = drm_gem_fb_create_with_dirty,
	.atomic_check = drm_atomic_helper_check,
	.atomic_commit = drm_atomic_helper_commit,
};

/* ---- setup ---------------------------------------------------------------- */

static int n564_take_clocks(struct n564 *p, struct device_node *np)
{
	int i, n = of_clk_get_parent_count(np);

	for (i = 0; i < n && i < ARRAY_SIZE(p->clks); i++) {
		struct clk *c = of_clk_get(np, i);

		if (IS_ERR(c))
			return PTR_ERR(c);
		if (clk_prepare_enable(c)) {
			clk_put(c);
			return -EIO;
		}
		p->clks[p->nclks++] = c;
	}
	return 0;
}

static void n564_release_clocks(struct n564 *p)
{
	while (p->nclks--) {
		clk_disable_unprepare(p->clks[p->nclks]);
		clk_put(p->clks[p->nclks]);
	}
}

static void n564_init_mode(struct n564 *p, u32 w, u32 h)
{
	/* totals from the DSI video timing registers; assume 60 Hz */
	u32 htotal = rd(p, DSI_VIDEO_HSYNC_CTL) >> 16;
	u32 vtotal = htotal ? rd(p, DSI_VIDEO_VSYNC_PERIOD) / htotal : 0;
	struct drm_display_mode *m = &p->mode;

	if (htotal < w + 2 || vtotal < h + 2 || vtotal > 4 * h) {
		htotal = w + 140;
		vtotal = h + 60;
	}
	m->hdisplay = w;
	m->hsync_start = w + 1;
	m->hsync_end = w + 2;
	m->htotal = htotal;
	m->vdisplay = h;
	m->vsync_start = h + 1;
	m->vsync_end = h + 2;
	m->vtotal = vtotal;
	m->clock = DIV_ROUND_UP(htotal * vtotal * 60, 1000);
	m->width_mm = 94;	/* 7" 600x1024 panel, about 94 x 151 mm */
	m->height_mm = 151;
	m->type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED;
	drm_mode_set_name(m);
}

static int n564_count_irqs(struct n564 *p)
{
	int n;

	atomic_set(&p->irq_count, 0);
	wr(p, MDP_INTR_CLEAR, INTR_START_OF_FRAME | INTR_DMA_P_DONE);
	wr(p, MDP_INTR_ENABLE, rd(p, MDP_INTR_ENABLE) | INTR_START_OF_FRAME);
	msleep(200);
	wr(p, MDP_INTR_ENABLE, rd(p, MDP_INTR_ENABLE) & ~INTR_START_OF_FRAME);
	n = atomic_read(&p->irq_count);
	return n;
}

static int n564_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *fbnode, *gic;
	struct of_phandle_args irqspec = {};
	struct n564 *p;
	struct drm_device *drm;
	u32 size, w, h;
	int ret, n;

	fbnode = of_find_compatible_node(NULL, NULL, "simple-framebuffer");
	if (!fbnode)
		return dev_err_probe(dev, -ENODEV, "no simple-framebuffer node\n");

	p = devm_drm_dev_alloc(dev, &n564_driver, struct n564, drm);
	if (IS_ERR(p)) {
		of_node_put(fbnode);
		return PTR_ERR(p);
	}
	drm = &p->drm;
	platform_set_drvdata(pdev, p);

	p->mdp = devm_ioremap(dev, MDP_BASE, MDP_SIZE);
	if (!p->mdp) {
		ret = -ENOMEM;
		goto err_node;
	}
	p->boot_addr = rd(p, DMA_P_BUF_ADDR);
	p->boot_stride = rd(p, DMA_P_BUF_Y_STRIDE);
	p->boot_cfg = rd(p, DMA_P_CONFIG);
	size = rd(p, DMA_P_SIZE);
	w = size & 0xffff;
	h = size >> 16;
	if (!p->boot_addr || !w || !h || ((p->boot_cfg >> 19) & 3) != 3 || !rd(p, DSI_VIDEO_EN)) {
		ret = dev_err_probe(dev, -ENODEV, "MDP3 is not scanning out in DSI video mode\n");
		goto err_node;
	}

	/* hold the display clocks ourselves before simpledrm lets go of them */
	ret = n564_take_clocks(p, fbnode);
	if (ret) {
		dev_err(dev, "could not take the display clocks: %d\n", ret);
		goto err_clocks;
	}
	ret = aperture_remove_conflicting_devices(p->boot_addr, PAGE_ALIGN(p->boot_stride * h),
						  DRIVER_NAME);
	if (ret)
		goto err_clocks;

	dma_coerce_mask_and_coherent(dev, DMA_BIT_MASK(32));

	/* frame start interrupt: GIC SPI 72 */
	gic = of_find_compatible_node(NULL, NULL, "qcom,msm-qgic2");
	if (!gic)
		gic = of_find_compatible_node(NULL, NULL, "arm,cortex-a7-gic");
	if (use_irq && gic) {
		irqspec.np = gic;
		irqspec.args_count = 3;
		irqspec.args[0] = 0;			/* SPI */
		irqspec.args[1] = MDP_IRQ_SPI;
		irqspec.args[2] = IRQ_TYPE_LEVEL_HIGH;
		p->irq = irq_create_of_mapping(&irqspec);
	}
	of_node_put(gic);
	wr(p, MDP_INTR_ENABLE, 0);
	wr(p, MDP_INTR_CLEAR, 0xffffffff);
	if (p->irq > 0 && !devm_request_irq(dev, p->irq, n564_irq, 0, DRIVER_NAME, p)) {
		n = n564_count_irqs(p);
		p->irq_vblank = n > 0;
		dev_info(dev, "frame start interrupt: %d in 200 ms -> %s\n", n,
			 p->irq_vblank ? "vblank from the interrupt" : "vblank from a timer");
	} else {
		dev_info(dev, "vblank from a timer\n");
	}

	ret = drmm_mode_config_init(drm);
	if (ret)
		goto err_clocks;
	drm->mode_config.min_width = w;
	drm->mode_config.max_width = w;
	drm->mode_config.min_height = h;
	drm->mode_config.max_height = h;
	drm->mode_config.preferred_depth = 24;
	drm->mode_config.funcs = &n564_mode_config_funcs;
	n564_init_mode(p, w, h);

	/*
	 * "Unknown", like simpledrm, not DSI: sway ties touchscreens to built-in
	 * (eDP/LVDS/DSI) outputs and then turns touch with the output's
	 * rotation itself. n564-autorotate and Navigator already correct touch
	 * per orientation (libinput calibration), which turned it twice:
	 * landscape touches were 90 degrees off.
	 */
	ret = drm_connector_init(drm, &p->connector, &n564_connector_funcs, DRM_MODE_CONNECTOR_Unknown);
	if (ret)
		goto err_clocks;
	drm_connector_helper_add(&p->connector, &n564_connector_helpers);
	drm_connector_set_panel_orientation(&p->connector, DRM_MODE_PANEL_ORIENTATION_UNKNOWN);

	ret = drm_simple_display_pipe_init(drm, &p->pipe, &n564_pipe_funcs, n564_formats,
					   ARRAY_SIZE(n564_formats), NULL, &p->connector);
	if (ret)
		goto err_clocks;
	drm_plane_enable_fb_damage_clips(&p->pipe.plane);

	ret = drm_vblank_init(drm, 1);
	if (ret)
		goto err_clocks;
	drm_mode_config_reset(drm);

	ret = drm_dev_register(drm, 0);
	if (ret)
		goto err_clocks;
	drm_client_setup(drm, drm_format_info(DRM_FORMAT_XRGB8888));
	of_node_put(fbnode);
	dev_info(dev, "%ux%u %s, scanning %#x (stride %u) at load\n", w, h, p->mode.name,
		 p->boot_addr, p->boot_stride);
	return 0;

err_clocks:
	n564_release_clocks(p);
err_node:
	of_node_put(fbnode);
	return ret;
}

static void n564_remove(struct platform_device *pdev)
{
	struct n564 *p = platform_get_drvdata(pdev);

	drm_dev_unplug(&p->drm);
	drm_atomic_helper_shutdown(&p->drm);
	wr(p, MDP_INTR_ENABLE, 0);
	/* back to the bootloader's buffer before ours are freed */
	wr(p, DMA_P_BUF_ADDR, p->boot_addr);
	wr(p, DMA_P_BUF_Y_STRIDE, p->boot_stride);
	wr(p, DMA_P_CONFIG, p->boot_cfg);
	msleep(50);
	n564_release_clocks(p);
}

static void n564_shutdown(struct platform_device *pdev)
{
	struct n564 *p = platform_get_drvdata(pdev);

	drm_atomic_helper_shutdown(&p->drm);
}

static struct platform_driver n564_platform_driver = {
	.probe = n564_probe,
	.remove = n564_remove,
	.shutdown = n564_shutdown,
	.driver = {
		.name = DRIVER_NAME,
	},
};

static int __init n564_init(void)
{
	int ret;

	if (drm_name && *drm_name)
		n564_driver.name = drm_name;
	ret = platform_driver_register(&n564_platform_driver);

	if (ret)
		return ret;
	n564_pdev = platform_device_register_simple(DRIVER_NAME, -1, NULL, 0);
	if (IS_ERR(n564_pdev)) {
		platform_driver_unregister(&n564_platform_driver);
		return PTR_ERR(n564_pdev);
	}
	return 0;
}

static void __exit n564_exit(void)
{
	platform_device_unregister(n564_pdev);
	platform_driver_unregister(&n564_platform_driver);
}

module_init(n564_init);
module_exit(n564_exit);
MODULE_DESCRIPTION("MSM8909 MDP3 scanout KMS driver for the MiTAC N564");
MODULE_LICENSE("GPL");
