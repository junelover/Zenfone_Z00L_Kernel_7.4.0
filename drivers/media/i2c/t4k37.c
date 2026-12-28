// SPDX-License-Identifier: GPL-2.0
/*
 * Toshiba T4K37 13 MP camera sensor (rear camera of the ASUS ZenFone 2 Laser ZE500KL/ZE550KL).
 *
 * There is no datasheet. The register tables, PLL settings, gain model and timing come from
 * the stock Android sensor library (libmmcamera_t4k37.so): the common init table, the
 * 4096x3072 and 2048x1536 mode tables, analog gain at 0x0204 (12 bit, 55 = 1x, at most
 * 15.8x), per-colour digital gain at 0x0210..0x0217 (0x100 = 1x, at most 3.9x), coarse
 * integration time at 0x0202 with a 6-line margin, and 4 CSI-2 data lanes (lane assign 0x4320,
 * mask 0x1f). The driver structure follows the mainline T4KA3 driver.
 */

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/pm_runtime.h>
#include <linux/regmap.h>
#include <linux/regulator/consumer.h>

#include <media/v4l2-cci.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-fwnode.h>
#include <media/v4l2-subdev.h>

#define T4K37_REG_MODEL_ID		CCI_REG16(0x0000)
#define T4K37_MODEL_ID			0x1c21
#define T4K37_REG_STREAM		CCI_REG8(0x0100)
#define T4K37_REG_ORIENTATION		CCI_REG8(0x0101)
#define T4K37_HFLIP			BIT(0)
#define T4K37_VFLIP			BIT(1)
#define T4K37_REG_GROUP_HOLD		CCI_REG8(0x0104)
#define T4K37_REG_EXPOSURE		CCI_REG16(0x0202)
#define T4K37_EXPOSURE_MARGIN		6
#define T4K37_REG_AGAIN			CCI_REG16(0x0204)
#define T4K37_AGAIN_MIN			55	/* 1x */
#define T4K37_AGAIN_MAX			869	/* 15.8x */
#define T4K37_REG_DGAIN_GR		CCI_REG16(0x0210)
#define T4K37_REG_DGAIN_R		CCI_REG16(0x0212)
#define T4K37_REG_DGAIN_B		CCI_REG16(0x0214)
#define T4K37_REG_DGAIN_GB		CCI_REG16(0x0216)
#define T4K37_DGAIN_MIN			0x100	/* 1x */
#define T4K37_DGAIN_MAX			998	/* 3.9x */
#define T4K37_REG_VTS			CCI_REG16(0x0340)
#define T4K37_VTS_MAX			0xffff
#define T4K37_REG_TEST_PATTERN		CCI_REG8(0x0601)

#define T4K37_MCLK			19200000
#define T4K37_LANES			4
#define T4K37_BPP			10

/* Common init: 329 registers, from libmmcamera_t4k37.so */
static const struct cci_reg_sequence t4k37_init_regs[] = {
	{ CCI_REG8(0x0101), 0x00 },
	{ CCI_REG8(0x0103), 0x00 },
	{ CCI_REG8(0x0104), 0x00 },
	{ CCI_REG8(0x0105), 0x00 },
	{ CCI_REG8(0x0110), 0x00 },
	{ CCI_REG8(0x0111), 0x02 },
	{ CCI_REG8(0x0112), 0x0a },
	{ CCI_REG8(0x0113), 0x0a },
	{ CCI_REG8(0x0114), 0x03 },
	{ CCI_REG8(0x0115), 0x30 },
	{ CCI_REG8(0x0117), 0x32 },
	{ CCI_REG8(0x0130), 0x13 },
	{ CCI_REG8(0x0131), 0x33 },
	{ CCI_REG8(0x0141), 0x00 },
	{ CCI_REG8(0x0142), 0x00 },
	{ CCI_REG8(0x0143), 0x00 },
	{ CCI_REG8(0x0202), 0x0c },
	{ CCI_REG8(0x0203), 0x42 },
	{ CCI_REG8(0x0204), 0x00 },
	{ CCI_REG8(0x0205), 0x37 },
	{ CCI_REG8(0x0210), 0x01 },
	{ CCI_REG8(0x0211), 0x00 },
	{ CCI_REG8(0x0212), 0x01 },
	{ CCI_REG8(0x0213), 0x00 },
	{ CCI_REG8(0x0214), 0x01 },
	{ CCI_REG8(0x0215), 0x00 },
	{ CCI_REG8(0x0216), 0x01 },
	{ CCI_REG8(0x0217), 0x00 },
	{ CCI_REG8(0x0230), 0x00 },
	{ CCI_REG8(0x0232), 0x04 },
	{ CCI_REG8(0x0234), 0x00 },
	{ CCI_REG8(0x0235), 0x19 },
	{ CCI_REG8(0x0301), 0x02 },
	{ CCI_REG8(0x0303), 0x08 },
	{ CCI_REG8(0x0305), 0x03 },
	{ CCI_REG8(0x0306), 0x00 },
	{ CCI_REG8(0x0307), 0xd0 },
	{ CCI_REG8(0x030b), 0x02 },
	{ CCI_REG8(0x030d), 0x03 },
	{ CCI_REG8(0x030e), 0x00 },
	{ CCI_REG8(0x030f), 0x7e },
	{ CCI_REG8(0x0310), 0x00 },
	{ CCI_REG8(0x0340), 0x06 },
	{ CCI_REG8(0x0341), 0xae },
	{ CCI_REG8(0x0342), 0x0b },
	{ CCI_REG8(0x0343), 0x6c },
	{ CCI_REG8(0x0344), 0x00 },
	{ CCI_REG8(0x0346), 0x00 },
	{ CCI_REG8(0x0347), 0x00 },
	{ CCI_REG8(0x034a), 0x0c },
	{ CCI_REG8(0x034b), 0x2f },
	{ CCI_REG8(0x034c), 0x08 },
	{ CCI_REG8(0x034d), 0x38 },
	{ CCI_REG8(0x034e), 0x06 },
	{ CCI_REG8(0x034f), 0x18 },
	{ CCI_REG8(0x0401), 0x00 },
	{ CCI_REG8(0x0403), 0x00 },
	{ CCI_REG8(0x0404), 0x10 },
	{ CCI_REG8(0x0408), 0x00 },
	{ CCI_REG8(0x0409), 0x00 },
	{ CCI_REG8(0x040a), 0x00 },
	{ CCI_REG8(0x040b), 0x00 },
	{ CCI_REG8(0x040c), 0x08 },
	{ CCI_REG8(0x040d), 0x38 },
	{ CCI_REG8(0x040e), 0x06 },
	{ CCI_REG8(0x040f), 0x18 },
	{ CCI_REG8(0x0601), 0x00 },
	{ CCI_REG8(0x0602), 0x02 },
	{ CCI_REG8(0x0603), 0xc0 },
	{ CCI_REG8(0x0604), 0x02 },
	{ CCI_REG8(0x0605), 0xc0 },
	{ CCI_REG8(0x0606), 0x02 },
	{ CCI_REG8(0x0607), 0xc0 },
	{ CCI_REG8(0x0608), 0x02 },
	{ CCI_REG8(0x0609), 0xc0 },
	{ CCI_REG8(0x060a), 0x00 },
	{ CCI_REG8(0x060b), 0x00 },
	{ CCI_REG8(0x060c), 0x00 },
	{ CCI_REG8(0x060d), 0x00 },
	{ CCI_REG8(0x060e), 0x00 },
	{ CCI_REG8(0x060f), 0x00 },
	{ CCI_REG8(0x0610), 0x00 },
	{ CCI_REG8(0x0611), 0x00 },
	{ CCI_REG8(0x0800), 0x88 },
	{ CCI_REG8(0x0801), 0x38 },
	{ CCI_REG8(0x0802), 0x78 },
	{ CCI_REG8(0x0803), 0x48 },
	{ CCI_REG8(0x0804), 0x48 },
	{ CCI_REG8(0x0805), 0x40 },
	{ CCI_REG8(0x0806), 0x00 },
	{ CCI_REG8(0x0807), 0x48 },
	{ CCI_REG8(0x0808), 0x01 },
	{ CCI_REG8(0x0820), 0x07 },
	{ CCI_REG8(0x0821), 0xc8 },
	{ CCI_REG8(0x0822), 0x00 },
	{ CCI_REG8(0x0823), 0x00 },
	{ CCI_REG8(0x0900), 0x01 },
	{ CCI_REG8(0x0901), 0x01 },
	{ CCI_REG8(0x0902), 0x00 },
	{ CCI_REG8(0x0a05), 0x01 },
	{ CCI_REG8(0x0a06), 0x01 },
	{ CCI_REG8(0x0a07), 0x98 },
	{ CCI_REG8(0x0a0a), 0x01 },
	{ CCI_REG8(0x0a0b), 0x98 },
	{ CCI_REG8(0x0c00), 0x00 },
	{ CCI_REG8(0x0c02), 0x00 },
	{ CCI_REG8(0x0c04), 0x00 },
	{ CCI_REG8(0x0c05), 0x32 },
	{ CCI_REG8(0x0c06), 0x00 },
	{ CCI_REG8(0x0c07), 0x10 },
	{ CCI_REG8(0x0c08), 0x00 },
	{ CCI_REG8(0x0c09), 0x49 },
	{ CCI_REG8(0x0c0a), 0x01 },
	{ CCI_REG8(0x0c0b), 0x68 },
	{ CCI_REG8(0x0c0c), 0x00 },
	{ CCI_REG8(0x0c0d), 0x34 },
	{ CCI_REG8(0x0c0e), 0x00 },
	{ CCI_REG8(0x0c0f), 0x40 },
	{ CCI_REG8(0x0c12), 0x01 },
	{ CCI_REG8(0x0c14), 0x00 },
	{ CCI_REG8(0x0c15), 0x01 },
	{ CCI_REG8(0x0c16), 0x00 },
	{ CCI_REG8(0x0c17), 0x20 },
	{ CCI_REG8(0x0c18), 0x00 },
	{ CCI_REG8(0x0c19), 0x40 },
	{ CCI_REG8(0x0c1a), 0x00 },
	{ CCI_REG8(0x0c1b), 0x00 },
	{ CCI_REG8(0x0f00), 0x00 },
	{ CCI_REG8(0x0f01), 0x01 },
	{ CCI_REG8(0x0f02), 0x01 },
	{ CCI_REG8(0x0f03), 0x40 },
	{ CCI_REG8(0x0f04), 0x00 },
	{ CCI_REG8(0x0f05), 0x40 },
	{ CCI_REG8(0x0f06), 0x01 },
	{ CCI_REG8(0x0f07), 0x00 },
	{ CCI_REG8(0x0f08), 0x01 },
	{ CCI_REG8(0x0f09), 0x00 },
	{ CCI_REG8(0x0f0a), 0x01 },
	{ CCI_REG8(0x0f0b), 0x00 },
	{ CCI_REG8(0x0f0c), 0x01 },
	{ CCI_REG8(0x0f0d), 0x00 },
	{ CCI_REG8(0x0f0e), 0x00 },
	{ CCI_REG8(0x0f0f), 0x01 },
	{ CCI_REG8(0x0f10), 0x50 },
	{ CCI_REG8(0x0f11), 0x00 },
	{ CCI_REG8(0x0f12), 0x50 },
	{ CCI_REG8(0x0f13), 0x01 },
	{ CCI_REG8(0x0f14), 0x00 },
	{ CCI_REG8(0x0f15), 0x01 },
	{ CCI_REG8(0x0f16), 0x00 },
	{ CCI_REG8(0x0f17), 0x01 },
	{ CCI_REG8(0x0f18), 0x00 },
	{ CCI_REG8(0x0f19), 0x01 },
	{ CCI_REG8(0x0f1a), 0x00 },
	{ CCI_REG8(0x0f1b), 0x00 },
	{ CCI_REG8(0x0f1c), 0x01 },
	{ CCI_REG8(0x0f1d), 0x60 },
	{ CCI_REG8(0x0f1e), 0x00 },
	{ CCI_REG8(0x0f1f), 0x60 },
	{ CCI_REG8(0x0f20), 0x01 },
	{ CCI_REG8(0x0f21), 0x00 },
	{ CCI_REG8(0x0f22), 0x01 },
	{ CCI_REG8(0x0f23), 0x00 },
	{ CCI_REG8(0x0f24), 0x01 },
	{ CCI_REG8(0x0f25), 0x00 },
	{ CCI_REG8(0x0f26), 0x01 },
	{ CCI_REG8(0x0f27), 0x00 },
	{ CCI_REG8(0x0f28), 0x00 },
	{ CCI_REG8(0x1101), 0x00 },
	{ CCI_REG8(0x1143), 0x00 },
	{ CCI_REG8(0x1202), 0x00 },
	{ CCI_REG8(0x1203), 0x19 },
	{ CCI_REG8(0x1204), 0x00 },
	{ CCI_REG8(0x1205), 0x40 },
	{ CCI_REG8(0x1210), 0x01 },
	{ CCI_REG8(0x1211), 0x00 },
	{ CCI_REG8(0x1212), 0x01 },
	{ CCI_REG8(0x1213), 0x00 },
	{ CCI_REG8(0x1214), 0x01 },
	{ CCI_REG8(0x1215), 0x00 },
	{ CCI_REG8(0x1216), 0x01 },
	{ CCI_REG8(0x1217), 0x00 },
	{ CCI_REG8(0x1230), 0x00 },
	{ CCI_REG8(0x1232), 0x04 },
	{ CCI_REG8(0x1234), 0x00 },
	{ CCI_REG8(0x1235), 0x19 },
	{ CCI_REG8(0x1340), 0x0c },
	{ CCI_REG8(0x1341), 0x80 },
	{ CCI_REG8(0x1342), 0x15 },
	{ CCI_REG8(0x1343), 0xe0 },
	{ CCI_REG8(0x1344), 0x00 },
	{ CCI_REG8(0x1346), 0x00 },
	{ CCI_REG8(0x1347), 0x00 },
	{ CCI_REG8(0x134a), 0x0c },
	{ CCI_REG8(0x134b), 0x2f },
	{ CCI_REG8(0x134c), 0x10 },
	{ CCI_REG8(0x134d), 0x70 },
	{ CCI_REG8(0x134e), 0x0c },
	{ CCI_REG8(0x134f), 0x30 },
	{ CCI_REG8(0x1401), 0x00 },
	{ CCI_REG8(0x1403), 0x00 },
	{ CCI_REG8(0x1404), 0x10 },
	{ CCI_REG8(0x1408), 0x00 },
	{ CCI_REG8(0x1409), 0x00 },
	{ CCI_REG8(0x140a), 0x00 },
	{ CCI_REG8(0x140b), 0x00 },
	{ CCI_REG8(0x140c), 0x10 },
	{ CCI_REG8(0x140d), 0x70 },
	{ CCI_REG8(0x140e), 0x0c },
	{ CCI_REG8(0x140f), 0x30 },
	{ CCI_REG8(0x1601), 0x00 },
	{ CCI_REG8(0x1602), 0x02 },
	{ CCI_REG8(0x1603), 0xc0 },
	{ CCI_REG8(0x1604), 0x02 },
	{ CCI_REG8(0x1605), 0xc0 },
	{ CCI_REG8(0x1606), 0x02 },
	{ CCI_REG8(0x1607), 0xc0 },
	{ CCI_REG8(0x1608), 0x02 },
	{ CCI_REG8(0x1609), 0xc0 },
	{ CCI_REG8(0x160a), 0x00 },
	{ CCI_REG8(0x160b), 0x00 },
	{ CCI_REG8(0x160c), 0x00 },
	{ CCI_REG8(0x160d), 0x00 },
	{ CCI_REG8(0x160e), 0x00 },
	{ CCI_REG8(0x160f), 0x00 },
	{ CCI_REG8(0x1610), 0x00 },
	{ CCI_REG8(0x1611), 0x00 },
	{ CCI_REG8(0x1900), 0x00 },
	{ CCI_REG8(0x1901), 0x00 },
	{ CCI_REG8(0x1902), 0x00 },
	{ CCI_REG8(0x3002), 0x0e },
	{ CCI_REG8(0x301a), 0x66 },
	{ CCI_REG8(0x301b), 0x66 },
	{ CCI_REG8(0x3024), 0x00 },
	{ CCI_REG8(0x3025), 0x7c },
	{ CCI_REG8(0x3053), 0xe0 },
	{ CCI_REG8(0x305d), 0x10 },
	{ CCI_REG8(0x305e), 0x06 },
	{ CCI_REG8(0x306b), 0x08 },
	{ CCI_REG8(0x3073), 0x26 },
	{ CCI_REG8(0x3074), 0x1a },
	{ CCI_REG8(0x3075), 0x0f },
	{ CCI_REG8(0x3076), 0x03 },
	{ CCI_REG8(0x307e), 0x02 },
	{ CCI_REG8(0x308d), 0x03 },
	{ CCI_REG8(0x308e), 0x20 },
	{ CCI_REG8(0x3091), 0x04 },
	{ CCI_REG8(0x3096), 0x75 },
	{ CCI_REG8(0x3097), 0x7e },
	{ CCI_REG8(0x3098), 0x20 },
	{ CCI_REG8(0x30a0), 0x82 },
	{ CCI_REG8(0x30ab), 0x30 },
	{ CCI_REG8(0x30b0), 0x3e },
	{ CCI_REG8(0x30b2), 0x1f },
	{ CCI_REG8(0x30b4), 0x3e },
	{ CCI_REG8(0x30b6), 0x1f },
	{ CCI_REG8(0x30cc), 0xc0 },
	{ CCI_REG8(0x30cf), 0x75 },
	{ CCI_REG8(0x30d2), 0xb3 },
	{ CCI_REG8(0x30d5), 0x09 },
	{ CCI_REG8(0x30e5), 0x80 },
	{ CCI_REG8(0x3134), 0x01 },
	{ CCI_REG8(0x314d), 0x80 },
	{ CCI_REG8(0x3165), 0x67 },
	{ CCI_REG8(0x3169), 0x77 },
	{ CCI_REG8(0x316a), 0x77 },
	{ CCI_REG8(0x3173), 0x30 },
	{ CCI_REG8(0x31b1), 0x40 },
	{ CCI_REG8(0x31c1), 0x27 },
	{ CCI_REG8(0x31db), 0x15 },
	{ CCI_REG8(0x31dc), 0xe0 },
	{ CCI_REG8(0x3204), 0x00 },
	{ CCI_REG8(0x3231), 0x00 },
	{ CCI_REG8(0x3232), 0x00 },
	{ CCI_REG8(0x3233), 0x00 },
	{ CCI_REG8(0x3234), 0x00 },
	{ CCI_REG8(0x3282), 0xc0 },
	{ CCI_REG8(0x3284), 0x06 },
	{ CCI_REG8(0x3285), 0x03 },
	{ CCI_REG8(0x3286), 0x02 },
	{ CCI_REG8(0x328a), 0x03 },
	{ CCI_REG8(0x328b), 0x02 },
	{ CCI_REG8(0x3290), 0x20 },
	{ CCI_REG8(0x3294), 0x10 },
	{ CCI_REG8(0x32a8), 0x84 },
	{ CCI_REG8(0x32b3), 0x10 },
	{ CCI_REG8(0x32b4), 0x1f },
	{ CCI_REG8(0x32b7), 0x3b },
	{ CCI_REG8(0x32bb), 0x0f },
	{ CCI_REG8(0x32bc), 0x0f },
	{ CCI_REG8(0x32be), 0x04 },
	{ CCI_REG8(0x32bf), 0x0f },
	{ CCI_REG8(0x32c0), 0x0f },
	{ CCI_REG8(0x32c6), 0x50 },
	{ CCI_REG8(0x32c8), 0x0e },
	{ CCI_REG8(0x32c9), 0x0e },
	{ CCI_REG8(0x32ca), 0x0e },
	{ CCI_REG8(0x32cb), 0x0e },
	{ CCI_REG8(0x32cc), 0x0e },
	{ CCI_REG8(0x32cd), 0x0e },
	{ CCI_REG8(0x32ce), 0x08 },
	{ CCI_REG8(0x32cf), 0x08 },
	{ CCI_REG8(0x32d0), 0x08 },
	{ CCI_REG8(0x32d1), 0x0f },
	{ CCI_REG8(0x32d2), 0x0f },
	{ CCI_REG8(0x32d3), 0x0f },
	{ CCI_REG8(0x32d4), 0x08 },
	{ CCI_REG8(0x32d5), 0x08 },
	{ CCI_REG8(0x32d6), 0x08 },
	{ CCI_REG8(0x32dd), 0x02 },
	{ CCI_REG8(0x32e0), 0x20 },
	{ CCI_REG8(0x32e1), 0x20 },
	{ CCI_REG8(0x32e2), 0x20 },
	{ CCI_REG8(0x32f4), 0x03 },
	{ CCI_REG8(0x32f7), 0x00 },
	{ CCI_REG8(0x3301), 0x05 },
	{ CCI_REG8(0x3307), 0x37 },
	{ CCI_REG8(0x3308), 0x36 },
	{ CCI_REG8(0x3309), 0x0d },
	{ CCI_REG8(0x3383), 0x08 },
	{ CCI_REG8(0x3384), 0x10 },
	{ CCI_REG8(0x338c), 0x05 },
	{ CCI_REG8(0x3424), 0x00 },
	{ CCI_REG8(0x3425), 0x78 },
	{ CCI_REG8(0x3427), 0x00 },
	{ CCI_REG8(0x3430), 0xa7 },
	{ CCI_REG8(0x3431), 0x60 },
	{ CCI_REG8(0x3432), 0x11 },
	{ CCI_REG8(0x3439), 0x01 },
};

/*
 * 4096x3072 full resolution (res 0): 37 registers, from libmmcamera_t4k37.so, but with the clock
 * tree of the binned mode below and longer lines (4096 pixels need 30.8 us on that link; at the
 * stock HTS of 4546 the end of every line was cut off): 8.8 fps instead of 28. At the stock 403.2 MHz (504 MB/s) the
 * VFE's write master overflows (no bus bandwidth votes on this platform) and every other line
 * loses a few pixels, which scrambles the whole picture. The mode is only used for stills.
 */
static const struct cci_reg_sequence t4k37_4096x3072_regs[] = {
	{ CCI_REG8(0x0113), 0x0a },
	{ CCI_REG8(0x0301), 0x02 },
	{ CCI_REG8(0x0303), 0x08 },
	{ CCI_REG8(0x0305), 0x03 },
	{ CCI_REG8(0x030b), 0x03 },
	{ CCI_REG8(0x0340), 0x0c },
	{ CCI_REG8(0x0341), 0x60 },
	{ CCI_REG8(0x0342), 0x15 },
	{ CCI_REG8(0x0343), 0x18 },
	{ CCI_REG8(0x0346), 0x00 },
	{ CCI_REG8(0x0347), 0x00 },
	{ CCI_REG8(0x034a), 0x0c },
	{ CCI_REG8(0x034b), 0x2f },
	{ CCI_REG8(0x034c), 0x10 },
	{ CCI_REG8(0x034d), 0x00 },
	{ CCI_REG8(0x034e), 0x0c },
	{ CCI_REG8(0x034f), 0x00 },
	{ CCI_REG8(0x0401), 0x00 },
	{ CCI_REG8(0x0404), 0x10 },
	{ CCI_REG8(0x0409), 0x38 },
	{ CCI_REG8(0x040a), 0x00 },
	{ CCI_REG8(0x040b), 0x18 },
	{ CCI_REG8(0x040c), 0x10 },
	{ CCI_REG8(0x040d), 0x00 },
	{ CCI_REG8(0x040e), 0x0c },
	{ CCI_REG8(0x040f), 0x00 },
	{ CCI_REG8(0x0801), 0x20 },
	{ CCI_REG8(0x0820), 0x05 },
	{ CCI_REG8(0x0821), 0x33 },
	{ CCI_REG8(0x0900), 0x00 },
	{ CCI_REG8(0x0901), 0x00 },
	{ CCI_REG8(0x0902), 0x00 },
	{ CCI_REG8(0x32f7), 0x00 },
	{ CCI_REG8(0x3294), 0x10 },
	{ CCI_REG8(0x3295), 0x20 },
	{ CCI_REG8(0x3169), 0x77 },
	{ CCI_REG8(0x316a), 0x77 },
};

/* 2048x1536 2x2 binned, 30 fps (res 2): 37 registers, from libmmcamera_t4k37.so */
static const struct cci_reg_sequence t4k37_2048x1536_regs[] = {
	{ CCI_REG8(0x0113), 0x0a },
	{ CCI_REG8(0x0301), 0x02 },
	{ CCI_REG8(0x0303), 0x08 },
	{ CCI_REG8(0x0305), 0x03 },
	{ CCI_REG8(0x030b), 0x03 },
	{ CCI_REG8(0x0340), 0x06 },
	{ CCI_REG8(0x0341), 0xbc },
	{ CCI_REG8(0x0342), 0x0b },
	{ CCI_REG8(0x0343), 0x6c },
	{ CCI_REG8(0x0346), 0x00 },
	{ CCI_REG8(0x0347), 0x00 },
	{ CCI_REG8(0x034a), 0x0c },
	{ CCI_REG8(0x034b), 0x2f },
	{ CCI_REG8(0x034c), 0x08 },
	{ CCI_REG8(0x034d), 0x00 },
	{ CCI_REG8(0x034e), 0x06 },
	{ CCI_REG8(0x034f), 0x00 },
	{ CCI_REG8(0x0401), 0x00 },
	{ CCI_REG8(0x0404), 0x10 },
	{ CCI_REG8(0x0409), 0x1c },
	{ CCI_REG8(0x040a), 0x00 },
	{ CCI_REG8(0x040b), 0x0c },
	{ CCI_REG8(0x040c), 0x08 },
	{ CCI_REG8(0x040d), 0x00 },
	{ CCI_REG8(0x040e), 0x06 },
	{ CCI_REG8(0x040f), 0x00 },
	{ CCI_REG8(0x0801), 0x20 },
	{ CCI_REG8(0x0820), 0x05 },
	{ CCI_REG8(0x0821), 0x33 },
	{ CCI_REG8(0x0900), 0x01 },
	{ CCI_REG8(0x0901), 0x01 },
	{ CCI_REG8(0x0902), 0x00 },
	{ CCI_REG8(0x32f7), 0x00 },
	{ CCI_REG8(0x3294), 0x10 },
	{ CCI_REG8(0x3295), 0x20 },
	{ CCI_REG8(0x3169), 0x77 },
	{ CCI_REG8(0x316a), 0x77 },
};

struct t4k37_mode {
	u32 width;
	u32 height;
	u32 hts;
	u32 vts;		/* default frame length */
	u64 pixel_rate;		/* vt_pixel_clk from the stock output table */
	u32 link_freq_index;
	const struct cci_reg_sequence *regs;
	unsigned int num_regs;
};

/* CSI-2 DDR clock = pixel rate * bpp / (2 * lanes) */
static const s64 t4k37_link_freqs[] = {
	403200000LL * T4K37_BPP / (2 * T4K37_LANES),	/* 504 MHz */
	151200000LL * T4K37_BPP / (2 * T4K37_LANES),	/* 189 MHz */
};

static const struct t4k37_mode t4k37_modes[] = {
	{
		.width = 4096, .height = 3072, .hts = 5400, .vts = 3168,
		.pixel_rate = 151200000, .link_freq_index = 1,
		.regs = t4k37_4096x3072_regs,
		.num_regs = ARRAY_SIZE(t4k37_4096x3072_regs),
	},
	{
		.width = 2048, .height = 1536, .hts = 2924, .vts = 1724,
		.pixel_rate = 151200000, .link_freq_index = 1,
		.regs = t4k37_2048x1536_regs,
		.num_regs = ARRAY_SIZE(t4k37_2048x1536_regs),
	},
};

static const char * const t4k37_supply_names[] = { "vio", "vana", "vdig" };

static const char * const t4k37_test_pattern_menu[] = {
	"Disabled", "Solid Colour", "Colour Bars", "Fade To Grey Colour Bars", "PN9",
};

/* Default (no flip) Bayer order; index by (vflip << 1 | hflip). Verified with test patterns. */
static const u32 t4k37_codes[] = {
	MEDIA_BUS_FMT_SGRBG10_1X10,	/* none */
	MEDIA_BUS_FMT_SRGGB10_1X10,	/* hflip */
	MEDIA_BUS_FMT_SBGGR10_1X10,	/* vflip */
	MEDIA_BUS_FMT_SGBRG10_1X10,	/* both */
};

struct t4k37 {
	struct device *dev;
	struct regmap *regmap;
	struct v4l2_subdev sd;
	struct media_pad pad;
	struct clk *mclk;
	struct gpio_desc *reset;
	struct regulator_bulk_data supplies[ARRAY_SIZE(t4k37_supply_names)];

	struct v4l2_ctrl_handler ctrls;
	struct v4l2_ctrl *link_freq;
	struct v4l2_ctrl *pixel_rate;
	struct v4l2_ctrl *vblank;
	struct v4l2_ctrl *hblank;
	struct v4l2_ctrl *exposure;
	struct v4l2_ctrl *hflip;
	struct v4l2_ctrl *vflip;

	const struct t4k37_mode *mode;
};

static inline struct t4k37 *to_t4k37(struct v4l2_subdev *sd)
{
	return container_of(sd, struct t4k37, sd);
}

static u32 t4k37_code(struct t4k37 *s)
{
	int i = 0;

	if (s->hflip && s->hflip->val)
		i |= 1;
	if (s->vflip && s->vflip->val)
		i |= 2;
	return t4k37_codes[i];
}

static int t4k37_power_on(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct t4k37 *s = to_t4k37(sd);
	int ret;

	ret = regulator_bulk_enable(ARRAY_SIZE(s->supplies), s->supplies);
	if (ret)
		return ret;

	ret = clk_prepare_enable(s->mclk);
	if (ret) {
		regulator_bulk_disable(ARRAY_SIZE(s->supplies), s->supplies);
		return ret;
	}
	usleep_range(1000, 1500);
	/* Stock: reset low 1 ms, then high and wait 5 ms. */
	gpiod_set_value_cansleep(s->reset, 1);
	usleep_range(1000, 1500);
	gpiod_set_value_cansleep(s->reset, 0);
	usleep_range(8000, 10000);
	return 0;
}

static int t4k37_power_off(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct t4k37 *s = to_t4k37(sd);

	gpiod_set_value_cansleep(s->reset, 1);
	clk_disable_unprepare(s->mclk);
	regulator_bulk_disable(ARRAY_SIZE(s->supplies), s->supplies);
	return 0;
}

static int t4k37_set_ctrl(struct v4l2_ctrl *ctrl)
{
	struct t4k37 *s = container_of(ctrl->handler, struct t4k37, ctrls);
	int ret = 0;

	if (ctrl->id == V4L2_CID_VBLANK) {
		int max = s->mode->height + ctrl->val - T4K37_EXPOSURE_MARGIN;

		__v4l2_ctrl_modify_range(s->exposure, s->exposure->minimum, max, 1,
					 min_t(int, s->exposure->default_value, max));
	}

	if (!pm_runtime_get_if_in_use(s->dev))
		return 0;

	switch (ctrl->id) {
	case V4L2_CID_EXPOSURE:
		ret = cci_write(s->regmap, T4K37_REG_EXPOSURE, ctrl->val, NULL);
		break;
	case V4L2_CID_ANALOGUE_GAIN:
		ret = cci_write(s->regmap, T4K37_REG_AGAIN, ctrl->val, NULL);
		break;
	case V4L2_CID_DIGITAL_GAIN:
		cci_write(s->regmap, T4K37_REG_DGAIN_GR, ctrl->val, &ret);
		cci_write(s->regmap, T4K37_REG_DGAIN_R, ctrl->val, &ret);
		cci_write(s->regmap, T4K37_REG_DGAIN_B, ctrl->val, &ret);
		cci_write(s->regmap, T4K37_REG_DGAIN_GB, ctrl->val, &ret);
		break;
	case V4L2_CID_VBLANK:
		ret = cci_write(s->regmap, T4K37_REG_VTS, s->mode->height + ctrl->val, NULL);
		break;
	case V4L2_CID_HFLIP:
	case V4L2_CID_VFLIP:
		ret = cci_write(s->regmap, T4K37_REG_ORIENTATION,
				(s->hflip->val ? T4K37_HFLIP : 0) |
				(s->vflip->val ? T4K37_VFLIP : 0), NULL);
		break;
	case V4L2_CID_TEST_PATTERN:
		ret = cci_write(s->regmap, T4K37_REG_TEST_PATTERN, ctrl->val, NULL);
		break;
	default:
		ret = -EINVAL;
	}

	pm_runtime_put(s->dev);
	return ret;
}

static const struct v4l2_ctrl_ops t4k37_ctrl_ops = {
	.s_ctrl = t4k37_set_ctrl,
};

static void t4k37_update_mode_ctrls(struct t4k37 *s)
{
	const struct t4k37_mode *m = s->mode;
	int vblank = m->vts - m->height;

	__v4l2_ctrl_s_ctrl(s->link_freq, m->link_freq_index);
	__v4l2_ctrl_s_ctrl_int64(s->pixel_rate, m->pixel_rate);
	__v4l2_ctrl_modify_range(s->hblank, m->hts - m->width, m->hts - m->width, 1,
				 m->hts - m->width);
	__v4l2_ctrl_modify_range(s->vblank, vblank, T4K37_VTS_MAX - m->height, 1, vblank);
	__v4l2_ctrl_s_ctrl(s->vblank, vblank);
}

static int t4k37_enable_streams(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
				u32 pad, u64 streams_mask)
{
	struct t4k37 *s = to_t4k37(sd);
	int ret;

	ret = pm_runtime_resume_and_get(s->dev);
	if (ret)
		return ret;

	ret = cci_multi_reg_write(s->regmap, t4k37_init_regs, ARRAY_SIZE(t4k37_init_regs), NULL);
	cci_write(s->regmap, T4K37_REG_GROUP_HOLD, 1, &ret);
	cci_multi_reg_write(s->regmap, s->mode->regs, s->mode->num_regs, &ret);
	if (ret)
		goto err;

	ret = __v4l2_ctrl_handler_setup(&s->ctrls);
	cci_write(s->regmap, T4K37_REG_GROUP_HOLD, 0, &ret);
	cci_write(s->regmap, T4K37_REG_STREAM, 1, &ret);
	if (ret)
		goto err;

	__v4l2_ctrl_grab(s->hflip, true);
	__v4l2_ctrl_grab(s->vflip, true);
	return 0;

err:
	dev_err(s->dev, "failed to start streaming: %d\n", ret);
	pm_runtime_put(s->dev);
	return ret;
}

static int t4k37_disable_streams(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
				 u32 pad, u64 streams_mask)
{
	struct t4k37 *s = to_t4k37(sd);

	cci_write(s->regmap, T4K37_REG_STREAM, 0, NULL);
	__v4l2_ctrl_grab(s->hflip, false);
	__v4l2_ctrl_grab(s->vflip, false);
	pm_runtime_put(s->dev);
	return 0;
}

static void t4k37_fill_fmt(struct t4k37 *s, const struct t4k37_mode *m,
			   struct v4l2_mbus_framefmt *f)
{
	f->width = m->width;
	f->height = m->height;
	f->code = t4k37_code(s);
	f->field = V4L2_FIELD_NONE;
	f->colorspace = V4L2_COLORSPACE_RAW;
	f->ycbcr_enc = V4L2_YCBCR_ENC_601;
	f->quantization = V4L2_QUANTIZATION_FULL_RANGE;
	f->xfer_func = V4L2_XFER_FUNC_NONE;
}

static int t4k37_enum_mbus_code(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
				struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->index)
		return -EINVAL;
	code->code = t4k37_code(to_t4k37(sd));
	return 0;
}

static int t4k37_enum_frame_size(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
				 struct v4l2_subdev_frame_size_enum *fse)
{
	if (fse->index >= ARRAY_SIZE(t4k37_modes) || fse->code != t4k37_code(to_t4k37(sd)))
		return -EINVAL;
	fse->min_width = fse->max_width = t4k37_modes[fse->index].width;
	fse->min_height = fse->max_height = t4k37_modes[fse->index].height;
	return 0;
}

static int t4k37_set_fmt(struct v4l2_subdev *sd, const struct v4l2_subdev_client_info *ci,
			 struct v4l2_subdev_state *state, struct v4l2_subdev_format *fmt)
{
	struct t4k37 *s = to_t4k37(sd);
	const struct t4k37_mode *m;

	m = v4l2_find_nearest_size(t4k37_modes, ARRAY_SIZE(t4k37_modes), width, height,
				   fmt->format.width, fmt->format.height);
	t4k37_fill_fmt(s, m, &fmt->format);
	*v4l2_subdev_state_get_format(state, 0) = fmt->format;

	if (fmt->which == V4L2_SUBDEV_FORMAT_ACTIVE) {
		s->mode = m;
		t4k37_update_mode_ctrls(s);
	}
	return 0;
}

static int t4k37_get_selection(struct v4l2_subdev *sd, const struct v4l2_subdev_client_info *ci,
			       struct v4l2_subdev_state *state, struct v4l2_subdev_selection *sel)
{
	switch (sel->target) {
	case V4L2_SEL_TGT_CROP:
	case V4L2_SEL_TGT_CROP_DEFAULT:
	case V4L2_SEL_TGT_CROP_BOUNDS:
	case V4L2_SEL_TGT_NATIVE_SIZE:
		sel->r.left = 0;
		sel->r.top = 0;
		sel->r.width = 4096;
		sel->r.height = 3072;
		return 0;
	}
	return -EINVAL;
}

static int t4k37_init_state(struct v4l2_subdev *sd, struct v4l2_subdev_state *state)
{
	struct v4l2_subdev_format fmt = {
		.which = V4L2_SUBDEV_FORMAT_TRY,
		.format = { .width = t4k37_modes[0].width, .height = t4k37_modes[0].height },
	};

	return t4k37_set_fmt(sd, NULL, state, &fmt);
}

static const struct v4l2_subdev_video_ops t4k37_video_ops = {
	.s_stream = v4l2_subdev_s_stream_helper,
};

static const struct v4l2_subdev_pad_ops t4k37_pad_ops = {
	.enum_mbus_code = t4k37_enum_mbus_code,
	.enum_frame_size = t4k37_enum_frame_size,
	.get_fmt = v4l2_subdev_get_fmt,
	.set_fmt = t4k37_set_fmt,
	.get_selection = t4k37_get_selection,
	.enable_streams = t4k37_enable_streams,
	.disable_streams = t4k37_disable_streams,
};

static const struct v4l2_subdev_ops t4k37_subdev_ops = {
	.video = &t4k37_video_ops,
	.pad = &t4k37_pad_ops,
};

static const struct v4l2_subdev_internal_ops t4k37_internal_ops = {
	.init_state = t4k37_init_state,
};

static int t4k37_init_controls(struct t4k37 *s)
{
	const struct v4l2_ctrl_ops *ops = &t4k37_ctrl_ops;
	const struct t4k37_mode *m = s->mode;
	struct v4l2_ctrl_handler *h = &s->ctrls;
	struct v4l2_fwnode_device_properties props;
	int ret;

	v4l2_ctrl_handler_init(h, 12);

	s->link_freq = v4l2_ctrl_new_int_menu(h, NULL, V4L2_CID_LINK_FREQ,
					      ARRAY_SIZE(t4k37_link_freqs) - 1,
					      m->link_freq_index, t4k37_link_freqs);
	s->pixel_rate = v4l2_ctrl_new_std(h, NULL, V4L2_CID_PIXEL_RATE, 1, 403200000, 1,
					  m->pixel_rate);
	s->hblank = v4l2_ctrl_new_std(h, NULL, V4L2_CID_HBLANK, m->hts - m->width,
				      m->hts - m->width, 1, m->hts - m->width);
	s->vblank = v4l2_ctrl_new_std(h, ops, V4L2_CID_VBLANK, m->vts - m->height,
				      T4K37_VTS_MAX - m->height, 1, m->vts - m->height);
	s->exposure = v4l2_ctrl_new_std(h, ops, V4L2_CID_EXPOSURE, 4,
					m->vts - T4K37_EXPOSURE_MARGIN, 1, 1000);
	v4l2_ctrl_new_std(h, ops, V4L2_CID_ANALOGUE_GAIN, T4K37_AGAIN_MIN, T4K37_AGAIN_MAX, 1,
			  T4K37_AGAIN_MIN);
	v4l2_ctrl_new_std(h, ops, V4L2_CID_DIGITAL_GAIN, T4K37_DGAIN_MIN, T4K37_DGAIN_MAX, 1,
			  T4K37_DGAIN_MIN);
	s->hflip = v4l2_ctrl_new_std(h, ops, V4L2_CID_HFLIP, 0, 1, 1, 0);
	s->vflip = v4l2_ctrl_new_std(h, ops, V4L2_CID_VFLIP, 0, 1, 1, 0);
	v4l2_ctrl_new_std_menu_items(h, ops, V4L2_CID_TEST_PATTERN,
				     ARRAY_SIZE(t4k37_test_pattern_menu) - 1, 0, 0,
				     t4k37_test_pattern_menu);

	ret = v4l2_fwnode_device_parse(s->dev, &props);
	if (ret)
		goto err;
	v4l2_ctrl_new_fwnode_properties(h, ops, &props);

	if (h->error) {
		ret = h->error;
		goto err;
	}

	s->link_freq->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	s->pixel_rate->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	s->hblank->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	s->hflip->flags |= V4L2_CTRL_FLAG_MODIFY_LAYOUT;
	s->vflip->flags |= V4L2_CTRL_FLAG_MODIFY_LAYOUT;
	s->sd.ctrl_handler = h;
	return 0;

err:
	v4l2_ctrl_handler_free(h);
	return ret;
}

static int t4k37_check_endpoint(struct t4k37 *s)
{
	struct v4l2_fwnode_endpoint ep = { .bus_type = V4L2_MBUS_CSI2_DPHY };
	struct fwnode_handle *fw;
	int ret;

	fw = fwnode_graph_get_next_endpoint(dev_fwnode(s->dev), NULL);
	if (!fw)
		return dev_err_probe(s->dev, -ENXIO, "no endpoint\n");
	ret = v4l2_fwnode_endpoint_parse(fw, &ep);
	fwnode_handle_put(fw);
	if (ret)
		return ret;
	if (ep.bus.mipi_csi2.num_data_lanes != T4K37_LANES)
		return dev_err_probe(s->dev, -EINVAL, "needs %d data lanes, DT has %u\n",
				     T4K37_LANES, ep.bus.mipi_csi2.num_data_lanes);
	return 0;
}

static int t4k37_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct t4k37 *s;
	u64 id = 0;
	unsigned int i;
	int ret;

	s = devm_kzalloc(dev, sizeof(*s), GFP_KERNEL);
	if (!s)
		return -ENOMEM;
	s->dev = dev;
	s->mode = &t4k37_modes[0];

	ret = t4k37_check_endpoint(s);
	if (ret)
		return ret;

	s->regmap = devm_cci_regmap_init_i2c(client, 16);
	if (IS_ERR(s->regmap))
		return PTR_ERR(s->regmap);

	s->mclk = devm_clk_get(dev, NULL);
	if (IS_ERR(s->mclk))
		return dev_err_probe(dev, PTR_ERR(s->mclk), "no clock\n");
	if (clk_get_rate(s->mclk) != T4K37_MCLK)
		dev_warn(dev, "clock is %lu Hz, tables expect %d Hz\n", clk_get_rate(s->mclk),
			 T4K37_MCLK);

	s->reset = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(s->reset))
		return dev_err_probe(dev, PTR_ERR(s->reset), "no reset GPIO\n");

	for (i = 0; i < ARRAY_SIZE(t4k37_supply_names); i++)
		s->supplies[i].supply = t4k37_supply_names[i];
	ret = devm_regulator_bulk_get(dev, ARRAY_SIZE(s->supplies), s->supplies);
	if (ret)
		return dev_err_probe(dev, ret, "no supplies\n");

	v4l2_i2c_subdev_init(&s->sd, client, &t4k37_subdev_ops);
	s->sd.internal_ops = &t4k37_internal_ops;

	ret = t4k37_power_on(dev);
	if (ret)
		return ret;

	ret = cci_read(s->regmap, T4K37_REG_MODEL_ID, &id, NULL);
	if (ret || id != T4K37_MODEL_ID) {
		dev_err(dev, "model ID 0x%04llx (%d), expected 0x%04x\n", id, ret,
			T4K37_MODEL_ID);
		ret = -ENODEV;
		goto err_power;
	}

	ret = t4k37_init_controls(s);
	if (ret)
		goto err_power;

	s->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE;
	s->sd.entity.function = MEDIA_ENT_F_CAM_SENSOR;
	s->pad.flags = MEDIA_PAD_FL_SOURCE;
	ret = media_entity_pads_init(&s->sd.entity, 1, &s->pad);
	if (ret)
		goto err_ctrls;

	s->sd.state_lock = s->ctrls.lock;
	ret = v4l2_subdev_init_finalize(&s->sd);
	if (ret)
		goto err_entity;

	pm_runtime_set_active(dev);
	pm_runtime_enable(dev);

	ret = v4l2_async_register_subdev_sensor(&s->sd);
	if (ret)
		goto err_pm;

	pm_runtime_set_autosuspend_delay(dev, 1000);
	pm_runtime_use_autosuspend(dev);
	pm_runtime_idle(dev);
	dev_info(dev, "T4K37 found, 4 lanes\n");
	return 0;

err_pm:
	pm_runtime_disable(dev);
	pm_runtime_set_suspended(dev);
	v4l2_subdev_cleanup(&s->sd);
err_entity:
	media_entity_cleanup(&s->sd.entity);
err_ctrls:
	v4l2_ctrl_handler_free(&s->ctrls);
err_power:
	t4k37_power_off(dev);
	return ret;
}

static void t4k37_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct t4k37 *s = to_t4k37(sd);

	v4l2_async_unregister_subdev(sd);
	v4l2_subdev_cleanup(sd);
	media_entity_cleanup(&sd->entity);
	v4l2_ctrl_handler_free(&s->ctrls);
	pm_runtime_disable(&client->dev);
	if (!pm_runtime_status_suspended(&client->dev))
		t4k37_power_off(&client->dev);
	pm_runtime_set_suspended(&client->dev);
}

static DEFINE_RUNTIME_DEV_PM_OPS(t4k37_pm_ops, t4k37_power_off, t4k37_power_on, NULL);

static const struct of_device_id t4k37_of_match[] = {
	{ .compatible = "toshiba,t4k37" },
	{ }
};
MODULE_DEVICE_TABLE(of, t4k37_of_match);

static struct i2c_driver t4k37_driver = {
	.driver = {
		.name = "t4k37",
		.of_match_table = t4k37_of_match,
		.pm = pm_ptr(&t4k37_pm_ops),
	},
	.probe = t4k37_probe,
	.remove = t4k37_remove,
};
module_i2c_driver(t4k37_driver);

MODULE_DESCRIPTION("Toshiba T4K37 camera sensor driver");
MODULE_LICENSE("GPL");
