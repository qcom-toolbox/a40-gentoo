// SPDX-License-Identifier: GPL-2.0
/*
 * Minimal DRM driver for the Galaxy A40 display (Exynos 7885 DECON-F).
 *
 * S-Boot powers the S6E8FC0 panel, sets up DSI and DECON, and scans out one
 * window: DECON window 3, fed by IDMA G0 (DMA regs at 0x148b1000), reading a
 * 1080x2340 XRGB8888 buffer at a physical address (DPU SysMMU bypassed), in
 * video mode. This driver keeps all of that and only page-flips: on each
 * plane update it writes the new buffer's address and stride into the IDMA
 * and requests a DECON shadow update for window 3, which the hardware
 * applies at the next frame. Waiting for that request to clear (at most one
 * frame) paces flips to the panel's 60 Hz, and the flip event is sent then.
 *
 * Buffers are DMA-contiguous (drm_gem_dma) from a dedicated reserved-memory
 * pool below 4 GiB (the IDMA address register is 32 bits), so Panfrost can
 * render straight into them through PRIME instead of the CPU copying every
 * frame into the simpledrm framebuffer.
 *
 * Blanking (DPMS) switches the backlight off and on through the separate
 * S6E8FC0 backlight driver. Not handled: DSI/panel power, other windows,
 * the DECON frame-done interrupt.
 */

#include <linux/aperture.h>
#include <linux/backlight.h>
#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_reserved_mem.h>
#include <linux/platform_device.h>

#include <drm/clients/drm_client_setup.h>
#include <drm/drm_atomic.h>
#include <drm/drm_atomic_helper.h>
#include <drm/drm_drv.h>
#include <drm/drm_fb_dma_helper.h>
#include <drm/drm_fbdev_dma.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_framebuffer.h>
#include <drm/drm_gem_atomic_helper.h>
#include <drm/drm_gem_dma_helper.h>
#include <drm/drm_gem_framebuffer_helper.h>
#include <drm/drm_modes.h>
#include <drm/drm_plane.h>
#include <drm/drm_print.h>
#include <drm/drm_probe_helper.h>
#include <drm/drm_vblank.h>

/* DECON (Samsung dpu_7885/regs-decon.h) */
#define DECON_GLOBAL_CONTROL		0x0000
#define  DECON_RUN_STATUS		BIT(4)
#define DECON_SHADOW_REG_UPDATE_REQ	0x0060
#define DECON_DATA_PATH_CONTROL_0	0x0214
#define  DECON_WIN_EN(w)		BIT(4 * (w))

/* IDMA (Samsung dpu_7885/regs-dpp.h, DMA region of each DPP) */
#define IDMA_SRC_SIZE			0x0010	/* source buffer: height << 16 | width (stride in px) */
#define IDMA_SRC_OFFSET			0x0014
#define IDMA_IMG_SIZE			0x0018	/* visible image: height << 16 | width */
#define IDMA_IN_BASE_ADDR_Y		0x0040

#define A40_WIN				3	/* DECON window S-Boot uses */
#define A40_W				1080
#define A40_H				2340
#define A40_FB_BASE			0xec000000	/* S-Boot / simple-framebuffer */
#define A40_FB_SIZE			0x01400000

struct a40_decon {
	struct drm_device drm;
	void __iomem *decon;
	void __iomem *dma;
	struct drm_plane plane;
	struct drm_crtc crtc;
	struct drm_encoder encoder;
	struct drm_connector connector;
	struct backlight_device *bl;
	int saved_brightness;
};

#define to_a40(d) container_of(d, struct a40_decon, drm)

/* S6E8FC0 timings from the stock DT: h-porch <bp fp sa> 14 30 10, v-porch 5 25 2 */
static const struct drm_display_mode a40_mode = {
	DRM_MODE_INIT(60, A40_W, A40_H, 63, 135),
	.hsync_start = A40_W + 30, .hsync_end = A40_W + 30 + 10, .htotal = A40_W + 30 + 10 + 14,
	.vsync_start = A40_H + 25, .vsync_end = A40_H + 25 + 2, .vtotal = A40_H + 25 + 2 + 5,
	.clock = (A40_W + 54) * (A40_H + 32) * 60 / 1000,
	.type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED,
};

static const u32 a40_formats[] = { DRM_FORMAT_XRGB8888, DRM_FORMAT_ARGB8888 };
static const u64 a40_modifiers[] = { DRM_FORMAT_MOD_LINEAR, DRM_FORMAT_MOD_INVALID };

/* ---- plane ---- */

static int a40_plane_atomic_check(struct drm_plane *plane, struct drm_atomic_commit *commit)
{
	struct drm_plane_state *ps = drm_atomic_get_new_plane_state(commit, plane);
	struct drm_crtc_state *cs = NULL;
	int ret;

	if (ps->crtc) {
		cs = drm_atomic_get_crtc_state(commit, ps->crtc);
		if (IS_ERR(cs))
			return PTR_ERR(cs);
	}
	ret = drm_atomic_helper_check_plane_state(ps, cs, DRM_PLANE_NO_SCALING,
						  DRM_PLANE_NO_SCALING, false, false);
	if (ret || !ps->visible)
		return ret;

	/* the window always shows the whole panel; the IDMA wants a 4-byte-pixel stride */
	if (ps->src_x || ps->src_y || drm_rect_width(&ps->dst) != A40_W ||
	    drm_rect_height(&ps->dst) != A40_H || ps->fb->pitches[0] % 4 ||
	    ps->fb->pitches[0] / 4 > 0x1fff)
		return -EINVAL;
	return 0;
}

static void a40_plane_atomic_update(struct drm_plane *plane, struct drm_atomic_commit *commit)
{
	struct drm_plane_state *ps = drm_atomic_get_new_plane_state(commit, plane);
	struct a40_decon *a40 = to_a40(plane->dev);
	dma_addr_t addr;

	if (!ps->fb || !ps->visible)
		return;

	addr = drm_fb_dma_get_gem_addr(ps->fb, ps, 0);
	writel(A40_H << 16 | ps->fb->pitches[0] / 4, a40->dma + IDMA_SRC_SIZE);
	writel(0, a40->dma + IDMA_SRC_OFFSET);
	writel(A40_H << 16 | A40_W, a40->dma + IDMA_IMG_SIZE);
	writel(lower_32_bits(addr), a40->dma + IDMA_IN_BASE_ADDR_Y);
}

static const struct drm_plane_helper_funcs a40_plane_helper_funcs = {
	.prepare_fb = drm_gem_plane_helper_prepare_fb,
	.atomic_check = a40_plane_atomic_check,
	.atomic_update = a40_plane_atomic_update,
};

static const struct drm_plane_funcs a40_plane_funcs = {
	.update_plane = drm_atomic_helper_update_plane,
	.disable_plane = drm_atomic_helper_disable_plane,
	.destroy = drm_plane_cleanup,
	.atomic_create_state = drm_atomic_helper_plane_create_state,
	.atomic_duplicate_state = drm_atomic_helper_plane_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_plane_destroy_state,
};

/* ---- crtc ---- */

static enum drm_mode_status a40_crtc_mode_valid(struct drm_crtc *crtc,
						 const struct drm_display_mode *mode)
{
	return mode->hdisplay == A40_W && mode->vdisplay == A40_H ? MODE_OK : MODE_BAD;
}

static int a40_crtc_atomic_check(struct drm_crtc *crtc, struct drm_atomic_commit *commit)
{
	struct drm_crtc_state *cs = drm_atomic_get_new_crtc_state(commit, crtc);
	int ret;

	if (cs->enable) {
		ret = drm_atomic_helper_check_crtc_primary_plane(cs);
		if (ret)
			return ret;
	}
	return drm_atomic_add_affected_planes(commit, crtc);
}

static void a40_crtc_atomic_flush(struct drm_crtc *crtc, struct drm_atomic_commit *commit)
{
	struct a40_decon *a40 = to_a40(crtc->dev);
	struct drm_pending_vblank_event *event = crtc->state->event;
	u32 v;

	/* latch the new IDMA registers at the next frame and wait for it */
	writel(readl(a40->decon + DECON_SHADOW_REG_UPDATE_REQ) | BIT(A40_WIN),
	       a40->decon + DECON_SHADOW_REG_UPDATE_REQ);
	if (readl_poll_timeout(a40->decon + DECON_SHADOW_REG_UPDATE_REQ, v,
			       !(v & BIT(A40_WIN)), 200, 50000))
		drm_dbg_kms(crtc->dev, "shadow update not latched\n");

	if (event) {
		crtc->state->event = NULL;
		spin_lock_irq(&crtc->dev->event_lock);
		drm_crtc_send_vblank_event(crtc, event);
		spin_unlock_irq(&crtc->dev->event_lock);
	}
}

/*
 * DSI, DECON and the panel stay as S-Boot set them up. "Off" (DPMS, before
 * suspend) only switches the backlight off through the S6E8FC0 backlight
 * device ("panel"), and "on" restores the brightness it had; the DECON keeps
 * scanning out the last frame meanwhile.
 */
static struct backlight_device *a40_backlight(struct a40_decon *a40)
{
	if (!a40->bl)
		a40->bl = backlight_device_get_by_name("panel");
	return a40->bl;
}

static void a40_crtc_atomic_enable(struct drm_crtc *crtc, struct drm_atomic_commit *commit)
{
	struct a40_decon *a40 = to_a40(crtc->dev);
	struct backlight_device *bl = a40_backlight(a40);

	if (bl && a40->saved_brightness > 0) {
		backlight_device_set_brightness(bl, a40->saved_brightness);
		a40->saved_brightness = 0;
	}
}

static void a40_crtc_atomic_disable(struct drm_crtc *crtc, struct drm_atomic_commit *commit)
{
	struct a40_decon *a40 = to_a40(crtc->dev);
	struct backlight_device *bl = a40_backlight(a40);

	if (bl && bl->props.brightness > 0) {
		a40->saved_brightness = bl->props.brightness;
		backlight_device_set_brightness(bl, 0);
	}
}

static const struct drm_crtc_helper_funcs a40_crtc_helper_funcs = {
	.mode_valid = a40_crtc_mode_valid,
	.atomic_check = a40_crtc_atomic_check,
	.atomic_flush = a40_crtc_atomic_flush,
	.atomic_enable = a40_crtc_atomic_enable,
	.atomic_disable = a40_crtc_atomic_disable,
};

static const struct drm_crtc_funcs a40_crtc_funcs = {
	.atomic_create_state = drm_atomic_helper_crtc_create_state,
	.destroy = drm_crtc_cleanup,
	.set_config = drm_atomic_helper_set_config,
	.page_flip = drm_atomic_helper_page_flip,
	.atomic_duplicate_state = drm_atomic_helper_crtc_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_crtc_destroy_state,
};

/* ---- encoder / connector ---- */

static const struct drm_encoder_funcs a40_encoder_funcs = {
	.destroy = drm_encoder_cleanup,
};

static int a40_connector_get_modes(struct drm_connector *connector)
{
	struct drm_display_mode *mode = drm_mode_duplicate(connector->dev, &a40_mode);

	if (!mode)
		return 0;
	drm_mode_set_name(mode);
	drm_mode_probed_add(connector, mode);
	connector->display_info.width_mm = mode->width_mm;
	connector->display_info.height_mm = mode->height_mm;
	return 1;
}

static const struct drm_connector_helper_funcs a40_connector_helper_funcs = {
	.get_modes = a40_connector_get_modes,
};

static const struct drm_connector_funcs a40_connector_funcs = {
	.reset = drm_atomic_helper_connector_reset,
	.fill_modes = drm_helper_probe_single_connector_modes,
	.destroy = drm_connector_cleanup,
	.atomic_duplicate_state = drm_atomic_helper_connector_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_connector_destroy_state,
};

/* ---- device ---- */

static const struct drm_mode_config_funcs a40_mode_config_funcs = {
	.fb_create = drm_gem_fb_create,
	.atomic_check = drm_atomic_helper_check,
	.atomic_commit = drm_atomic_helper_commit,
};

DEFINE_DRM_GEM_DMA_FOPS(a40_fops);

static const struct drm_driver a40_drm_driver = {
	.driver_features = DRIVER_MODESET | DRIVER_GEM | DRIVER_ATOMIC,
	/*
	 * "exynos" makes Mesa use its render-only (kmsro) path for this device by
	 * itself: scanout here, rendering on Panfrost. Only programs that open the
	 * KMS device (the compositor) take that path; clients render on Panfrost
	 * as usual, so no MESA_LOADER_DRIVER_OVERRIDE is needed. The in-tree
	 * exynos DRM driver never binds on this board.
	 */
	.name = "exynos",
	.desc = "Galaxy A40 DECON page-flip",
	.major = 1,
	.minor = 0,
	.fops = &a40_fops,
	DRM_GEM_DMA_DRIVER_OPS,
	DRM_FBDEV_DMA_DRIVER_OPS,
};

static int a40_decon_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct a40_decon *a40;
	struct drm_device *drm;
	u32 ctrl, path;
	int ret;

	a40 = devm_drm_dev_alloc(dev, &a40_drm_driver, struct a40_decon, drm);
	if (IS_ERR(a40))
		return PTR_ERR(a40);
	drm = &a40->drm;

	a40->decon = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(a40->decon))
		return PTR_ERR(a40->decon);
	a40->dma = devm_platform_ioremap_resource(pdev, 1);
	if (IS_ERR(a40->dma))
		return PTR_ERR(a40->dma);

	/* only take over a display S-Boot left running the way we expect */
	ctrl = readl(a40->decon + DECON_GLOBAL_CONTROL);
	path = readl(a40->decon + DECON_DATA_PATH_CONTROL_0);
	if (!(ctrl & DECON_RUN_STATUS) || !(path & DECON_WIN_EN(A40_WIN)))
		return dev_err_probe(dev, -ENODEV, "DECON not running window %d (ctrl %#x path %#x)\n",
				     A40_WIN, ctrl, path);

	ret = of_reserved_mem_device_init(dev);
	if (ret)
		return dev_err_probe(dev, ret, "no reserved memory pool\n");
	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;

	ret = drmm_mode_config_init(drm);
	if (ret)
		return ret;
	drm->mode_config.min_width = A40_W;
	drm->mode_config.max_width = 8191;
	drm->mode_config.min_height = A40_H;
	drm->mode_config.max_height = 8191;
	drm->mode_config.preferred_depth = 24;
	drm->mode_config.funcs = &a40_mode_config_funcs;

	ret = drm_universal_plane_init(drm, &a40->plane, 0, &a40_plane_funcs,
				       a40_formats, ARRAY_SIZE(a40_formats), a40_modifiers,
				       DRM_PLANE_TYPE_PRIMARY, NULL);
	if (ret)
		return ret;
	drm_plane_helper_add(&a40->plane, &a40_plane_helper_funcs);

	ret = drm_crtc_init_with_planes(drm, &a40->crtc, &a40->plane, NULL, &a40_crtc_funcs, NULL);
	if (ret)
		return ret;
	drm_crtc_helper_add(&a40->crtc, &a40_crtc_helper_funcs);

	ret = drm_encoder_init(drm, &a40->encoder, &a40_encoder_funcs, DRM_MODE_ENCODER_DSI, NULL);
	if (ret)
		return ret;
	a40->encoder.possible_crtcs = drm_crtc_mask(&a40->crtc);

	drm_connector_helper_add(&a40->connector, &a40_connector_helper_funcs);
	ret = drm_connector_init(drm, &a40->connector, &a40_connector_funcs, DRM_MODE_CONNECTOR_DSI);
	if (ret)
		return ret;
	ret = drm_connector_attach_encoder(&a40->connector, &a40->encoder);
	if (ret)
		return ret;

	drm_mode_config_reset(drm);

	/* kick simpledrm off the S-Boot framebuffer before we start flipping */
	ret = aperture_remove_conflicting_devices(A40_FB_BASE, A40_FB_SIZE, "a40-decon");
	if (ret)
		return ret;

	platform_set_drvdata(pdev, drm);
	ret = drm_dev_register(drm, 0);
	if (ret)
		return ret;

	drm_client_setup_with_fourcc(drm, DRM_FORMAT_XRGB8888);
	dev_info(dev, "DECON window %d page-flip on IDMA G0, %ux%u\n", A40_WIN, A40_W, A40_H);
	return 0;
}

static void a40_decon_remove(struct platform_device *pdev)
{
	struct drm_device *drm = platform_get_drvdata(pdev);
	struct a40_decon *a40 = to_a40(drm);

	drm_dev_unplug(drm);
	drm_atomic_helper_shutdown(drm);
	if (a40->bl)
		put_device(&a40->bl->dev);
	/* leave the panel on the S-Boot framebuffer (its content is stale) */
	writel(A40_H << 16 | A40_W, a40->dma + IDMA_SRC_SIZE);
	writel(A40_FB_BASE, a40->dma + IDMA_IN_BASE_ADDR_Y);
	writel(readl(a40->decon + DECON_SHADOW_REG_UPDATE_REQ) | BIT(A40_WIN),
	       a40->decon + DECON_SHADOW_REG_UPDATE_REQ);
}

static const struct of_device_id a40_decon_of_match[] = {
	{ .compatible = "samsung,a40-decon-flip" },
	{ }
};
MODULE_DEVICE_TABLE(of, a40_decon_of_match);

static struct platform_driver a40_decon_driver = {
	.probe = a40_decon_probe,
	.remove = a40_decon_remove,
	.driver = {
		.name = "a40-decon",
		.of_match_table = a40_decon_of_match,
	},
};
module_platform_driver(a40_decon_driver);

MODULE_DESCRIPTION("Galaxy A40 DECON page-flip DRM driver");
MODULE_LICENSE("GPL");
