// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 FIXME
// MPOS: derived from panel-asus-z00l-otm1284a.c using the vendor
// dsi-panel-cpt5p5-otm1284a-720p-video.dtsi (timings, init, reset).
// Generated with linux-mdss-dsi-panel-driver-generator from vendor device tree:
//   Copyright (c) 2013, The Linux Foundation. All rights reserved. (FIXME)

#include <linux/backlight.h>
#include <linux/delay.h>
#include <linux/device-id/of.h>
#include <linux/gpio/consumer.h>
#include <linux/module.h>
#include <linux/regulator/consumer.h>

#include <drm/drm_mipi_dsi.h>
#include <video/mipi_display.h>
#include <drm/drm_modes.h>
#include <drm/drm_panel.h>
#include <drm/drm_probe_helper.h>

struct cpt5p5_otm1284a {
	struct drm_panel panel;
	struct mipi_dsi_device *dsi;
	struct regulator *supply;
	struct gpio_desc *reset_gpio;
	struct gpio_desc *backlight_gpio;
	int last_brightness;	/* last DCS value sent, -1 = unknown (panel re-initialised) */
};

static inline struct cpt5p5_otm1284a *to_cpt5p5_otm1284a(struct drm_panel *panel)
{
	return container_of_const(panel, struct cpt5p5_otm1284a, panel);
}

static void cpt5p5_otm1284a_reset(struct cpt5p5_otm1284a *ctx)
{
	gpiod_set_value_cansleep(ctx->reset_gpio, 0);
	usleep_range(1000, 2000);
	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	usleep_range(1000, 2000);
	gpiod_set_value_cansleep(ctx->reset_gpio, 0);
	msleep(20);
}

static int cpt5p5_otm1284a_on(struct cpt5p5_otm1284a *ctx)
{
	struct mipi_dsi_multi_context dsi_ctx = { .dsi = ctx->dsi };

	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0x00, 0x00);
	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0xff, 0x12, 0x84, 0x01);
	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0x00, 0x80);
	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0xff, 0x12, 0x84);
	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0x00, 0xb1);
	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0xc6, 0x02);
	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0x00, 0xb4);
	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0xc6, 0x10);
	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0x00, 0x80);
	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0xb0, 0x01);
	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0x00, 0x81);
	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0xb0, 0x11);
	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0x00, 0x82);
	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0xb0, 0x01);
	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0x00, 0x83);
	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0xb0, 0x41);
	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0x00, 0x84);
	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0xb0, 0x06);
	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0x00, 0x91);
	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0xb0, 0x9a);
	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0x00, 0x00);
	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0xff, 0xff, 0xff, 0xff);
	mipi_dsi_dcs_exit_sleep_mode_multi(&dsi_ctx);
	mipi_dsi_msleep(&dsi_ctx, 125);
	mipi_dsi_dcs_set_display_on_multi(&dsi_ctx);
	mipi_dsi_usleep_range(&dsi_ctx, 5000, 6000);
	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0x53, 0x24);
	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0x5e, 0x0d);

	return dsi_ctx.accum_err;
}

static int cpt5p5_otm1284a_off(struct cpt5p5_otm1284a *ctx)
{
	struct mipi_dsi_multi_context dsi_ctx = { .dsi = ctx->dsi };

	mipi_dsi_generic_write_seq_multi(&dsi_ctx, 0x53, 0x00);
	mipi_dsi_dcs_set_display_off_multi(&dsi_ctx);
	mipi_dsi_msleep(&dsi_ctx, 150);
	mipi_dsi_dcs_enter_sleep_mode_multi(&dsi_ctx);
	mipi_dsi_msleep(&dsi_ctx, 120);

	return dsi_ctx.accum_err;
}

static int cpt5p5_otm1284a_prepare(struct drm_panel *panel)
{
	struct cpt5p5_otm1284a *ctx = to_cpt5p5_otm1284a(panel);
	struct device *dev = &ctx->dsi->dev;
	int ret;

	ret = regulator_enable(ctx->supply);
	if (ret < 0) {
		dev_err(dev, "Failed to enable regulator: %d\n", ret);
		return ret;
	}

	cpt5p5_otm1284a_reset(ctx);

	ret = cpt5p5_otm1284a_on(ctx);
	if (ret < 0) {
		dev_err(dev, "Failed to initialize panel: %d\n", ret);
		gpiod_set_value_cansleep(ctx->reset_gpio, 1);
		regulator_disable(ctx->supply);
		return ret;
	}

	return 0;
}

static int cpt5p5_otm1284a_unprepare(struct drm_panel *panel)
{
	struct cpt5p5_otm1284a *ctx = to_cpt5p5_otm1284a(panel);
	struct device *dev = &ctx->dsi->dev;
	int ret;

	ctx->last_brightness = -1;
	ret = cpt5p5_otm1284a_off(ctx);
	if (ret < 0)
		dev_err(dev, "Failed to un-initialize panel: %d\n", ret);

	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	regulator_disable(ctx->supply);

	return 0;
}

static const struct drm_display_mode cpt5p5_otm1284a_mode = {
	.clock = (720 + 92 + 2 + 74) * (1280 + 14 + 2 + 14) * 60 / 1000,
	.hdisplay = 720,
	.hsync_start = 720 + 92,
	.hsync_end = 720 + 92 + 2,
	.htotal = 720 + 92 + 2 + 74,
	.vdisplay = 1280,
	.vsync_start = 1280 + 14,
	.vsync_end = 1280 + 14 + 2,
	.vtotal = 1280 + 14 + 2 + 14,
	.width_mm = 68,
	.height_mm = 121,
	.type = DRM_MODE_TYPE_DRIVER,
};

static int cpt5p5_otm1284a_get_modes(struct drm_panel *panel,
			      struct drm_connector *connector)
{
	return drm_connector_helper_get_modes_fixed(connector, &cpt5p5_otm1284a_mode);
}

static const struct drm_panel_funcs cpt5p5_otm1284a_panel_funcs = {
	.prepare = cpt5p5_otm1284a_prepare,
	.unprepare = cpt5p5_otm1284a_unprepare,
	.get_modes = cpt5p5_otm1284a_get_modes,
};

static int cpt5p5_otm1284a_bl_update_status(struct backlight_device *bl)
{
	struct mipi_dsi_device *dsi = bl_get_data(bl);
	struct cpt5p5_otm1284a *ctx = mipi_dsi_get_drvdata(dsi);
	u16 brightness = backlight_get_brightness(bl);
	int ret;

	gpiod_set_value_cansleep(ctx->backlight_gpio, !!brightness);

	/*
	 * MPOS: send brightness exactly as the stock ASUS kernel does: a DCS short write
	 * (0x15) with ONE parameter byte, in high-speed mode (bl_ctrl_dcs, DTYPE_DCS_WRITE1).
	 * mipi_dsi_dcs_set_display_brightness() sends a long packet with two bytes
	 * (level, 0x00); while the slider streamed those during video, the OTM1284A lost
	 * sync and showed vertical colour stripes. Unchanged values are skipped, and a
	 * non-zero level never goes below the panel's minimum (stock bl-min-level 12).
	 */
	if (brightness && brightness < 12)
		brightness = 12;
	if (brightness == ctx->last_brightness)
		return 0;

	{
		u8 level = brightness;

		dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;
		ret = mipi_dsi_dcs_write(dsi, MIPI_DCS_SET_DISPLAY_BRIGHTNESS, &level, 1);
		dsi->mode_flags |= MIPI_DSI_MODE_LPM;
	}
	if (ret < 0)
		return ret;

	ctx->last_brightness = brightness;
	return 0;
}

static const struct backlight_ops cpt5p5_otm1284a_bl_ops = {
	.update_status = cpt5p5_otm1284a_bl_update_status,
};

static struct backlight_device *
cpt5p5_otm1284a_create_backlight(struct mipi_dsi_device *dsi)
{
	struct device *dev = &dsi->dev;
	const struct backlight_properties props = {
		.type = BACKLIGHT_RAW,
		.brightness = 255,
		.max_brightness = 255,
		/*
		 * MPOS: DCS brightness drives the LED PWM, which is ~linear in light output.
		 * Without this, drm_hwcomposer applies an extra perceptual curve on top of
		 * Android's slider curve.
		 */
		.scale = BACKLIGHT_SCALE_LINEAR,
	};

	return devm_backlight_device_register(dev, dev_name(dev), dev, dsi,
					      &cpt5p5_otm1284a_bl_ops, &props);
}

static int cpt5p5_otm1284a_probe(struct mipi_dsi_device *dsi)
{
	struct device *dev = &dsi->dev;
	struct cpt5p5_otm1284a *ctx;
	int ret;

	ctx = devm_drm_panel_alloc(dev, struct cpt5p5_otm1284a, panel,
				   &cpt5p5_otm1284a_panel_funcs,
				   DRM_MODE_CONNECTOR_DSI);
	if (IS_ERR(ctx))
		return PTR_ERR(ctx);

	ctx->supply = devm_regulator_get(dev, "power");
	if (IS_ERR(ctx->supply))
		return dev_err_probe(dev, PTR_ERR(ctx->supply),
				     "Failed to get power regulator\n");

	ctx->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(ctx->reset_gpio),
				     "Failed to get reset-gpios\n");

	ctx->backlight_gpio = devm_gpiod_get(dev, "backlight", GPIOD_OUT_LOW);
	if (IS_ERR(ctx->backlight_gpio))
		return dev_err_probe(dev, PTR_ERR(ctx->backlight_gpio),
				     "Failed to get backlight-gpios\n");

	ctx->dsi = dsi;
	ctx->last_brightness = -1;
	mipi_dsi_set_drvdata(dsi, ctx);

	dsi->lanes = 4;
	dsi->format = MIPI_DSI_FMT_RGB888;
	dsi->mode_flags = MIPI_DSI_MODE_VIDEO | MIPI_DSI_MODE_VIDEO_BURST |
			  MIPI_DSI_MODE_VIDEO_HSE | MIPI_DSI_MODE_NO_EOT_PACKET |
			  MIPI_DSI_CLOCK_NON_CONTINUOUS | MIPI_DSI_MODE_LPM;

	ctx->panel.prepare_prev_first = true;

	ctx->panel.backlight = cpt5p5_otm1284a_create_backlight(dsi);
	if (IS_ERR(ctx->panel.backlight))
		return dev_err_probe(dev, PTR_ERR(ctx->panel.backlight),
				     "Failed to create backlight\n");

	ret = devm_drm_panel_add(dev, &ctx->panel);
	if (ret)
		return ret;

	return devm_mipi_dsi_attach(dev, dsi);
}

static const struct of_device_id cpt5p5_otm1284a_of_match[] = {
	{ .compatible = "asus,z00l-cpt5p5-otm1284a" }, // FIXME
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, cpt5p5_otm1284a_of_match);

static struct mipi_dsi_driver cpt5p5_otm1284a_driver = {
	.probe = cpt5p5_otm1284a_probe,
	.driver = {
		.name = "panel-asus-z00l-cpt5p5-otm1284a",
		.of_match_table = cpt5p5_otm1284a_of_match,
	},
};
module_mipi_dsi_driver(cpt5p5_otm1284a_driver);

MODULE_AUTHOR("linux-mdss-dsi-panel-driver-generator <fix@me>"); // FIXME
MODULE_DESCRIPTION("DRM driver for cpt5p5 otm1284a 720p video mode dsi panel");
MODULE_LICENSE("GPL");
