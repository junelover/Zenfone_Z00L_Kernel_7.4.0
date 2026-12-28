// SPDX-License-Identifier: GPL-2.0-only
/*
 * Skyworks SKY81296 dual flash LED driver, torch mode only (MPOS).
 *
 * Register sequence from the ASUS ZE550KL (Zenfone 2 Laser) stock kernel
 * (drivers/media/platform/msm/camera_v2/sensor/flash/sky81296.c):
 *   init:  0x04=0x00 0x06=0x65 0x00=0x0a 0x01=0x0a 0x02=0xff 0x03=0x11
 *   torch: 0x04=0x11 (both LEDs in movie/torch mode), off: 0x04=0x00
 * with the enable GPIO high and the strobe ("flash now") GPIO low.
 * 0x03 holds the torch current, one nibble per LED (low = LED1, high = LED2): n = 0..9 is
 * (n + 1) * 25 mA (stock msm_led_i2c_trigger.c). 0x04 enables torch mode per LED: bit 0 =
 * LED1, bit 4 = LED2 (stock "low_first"/"low_second" arrays).
 *
 * The Zenfone 2 Laser flash is dual-tone: one warm (amber) and one cool (white) LED.
 * Brightness 1..6 sets the total torch current, 2 * level steps of 25 mA (50..300 mA; stock
 * torch used 50 mA per LED). The "tone" attribute shares it between the two LEDs: 0 = warm
 * LED only, 50 = both equally, 100 = cool LED only, each LED at most 200 mA. Which channel is the warm
 * one comes from the DT property "skyworks,warm-led" (1 or 2, default 2).
 */

#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/leds.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>

#define SKY81296_REG_FLASH1	0x00
#define SKY81296_REG_FLASH2	0x01
#define SKY81296_REG_TIMER	0x02
#define SKY81296_REG_MOVIE	0x03
#define SKY81296_REG_CTRL	0x04
#define SKY81296_REG_CFG	0x06

#define SKY81296_CTRL_OFF	0x00
#define SKY81296_CTRL_TORCH	0x11
#define SKY81296_MAX_LEVEL	6	/* torch levels: 2 * level steps of 25 mA in total */
#define SKY81296_LED_MAX_STEPS	8u	/* 200 mA per LED in torch mode */

struct sky81296 {
	struct i2c_client *client;
	struct led_classdev cdev;
	struct gpio_desc *enable_gpio;
	struct gpio_desc *strobe_gpio;
	struct mutex lock;
	bool powered;
	unsigned int tone;	/* 0 (warm) .. 100 (cool) */
	unsigned int warm_led;	/* 1 or 2 */
};

static int sky81296_write(struct sky81296 *chip, u8 reg, u8 val)
{
	int ret = i2c_smbus_write_byte_data(chip->client, reg, val);

	if (ret)
		dev_err(&chip->client->dev, "write %02x=%02x failed: %d\n",
			reg, val, ret);
	return ret;
}

static int sky81296_power_on(struct sky81296 *chip)
{
	static const u8 init[][2] = {
		{ SKY81296_REG_CTRL, SKY81296_CTRL_OFF },
		{ SKY81296_REG_CFG, 0x65 },
		{ SKY81296_REG_FLASH1, 0x0a },
		{ SKY81296_REG_FLASH2, 0x0a },
		{ SKY81296_REG_TIMER, 0xff },
		{ SKY81296_REG_MOVIE, 0x11 },
	};
	int i, ret;

	gpiod_set_value_cansleep(chip->strobe_gpio, 0);
	gpiod_set_value_cansleep(chip->enable_gpio, 1);
	msleep(20);

	for (i = 0; i < ARRAY_SIZE(init); i++) {
		ret = sky81296_write(chip, init[i][0], init[i][1]);
		if (ret) {
			gpiod_set_value_cansleep(chip->enable_gpio, 0);
			return ret;
		}
	}
	chip->powered = true;
	return 0;
}

static int sky81296_brightness_set(struct led_classdev *cdev,
				   enum led_brightness brightness)
{
	struct sky81296 *chip = container_of(cdev, struct sky81296, cdev);
	int ret = 0;

	mutex_lock(&chip->lock);
	if (brightness) {
		if (!chip->powered)
			ret = sky81296_power_on(chip);
		if (!ret) {
			/*
			 * MPOS: constant-total crossfade. Each brightness level is a budget of
			 * 2 * level movie-mode steps (25 mA each) shared by the two LEDs by tone,
			 * so the light keeps its strength while the colour moves from warm (0)
			 * through both (50) to cool (100). Each LED is held to 200 mA (8 steps)
			 * for continuous torch use.
			 */
			unsigned int level = min_t(unsigned int, brightness, SKY81296_MAX_LEVEL);
			unsigned int total = 2 * level;
			unsigned int warm = min(SKY81296_LED_MAX_STEPS,
						DIV_ROUND_CLOSEST(total * (100 - chip->tone), 100));
			unsigned int cool = min(SKY81296_LED_MAX_STEPS, total -
						DIV_ROUND_CLOSEST(total * (100 - chip->tone), 100));
			unsigned int l1 = chip->warm_led == 1 ? warm : cool;
			unsigned int l2 = chip->warm_led == 1 ? cool : warm;
			u8 ctrl = (l1 ? 0x01 : 0) | (l2 ? 0x10 : 0);

			ret = sky81296_write(chip, SKY81296_REG_MOVIE,
					     (l2 ? l2 - 1 : 0) << 4 | (l1 ? l1 - 1 : 0));
			if (!ret)
				ret = sky81296_write(chip, SKY81296_REG_CTRL, ctrl);
		}
	} else if (chip->powered) {
		ret = sky81296_write(chip, SKY81296_REG_CTRL, SKY81296_CTRL_OFF);
		gpiod_set_value_cansleep(chip->enable_gpio, 0);
		chip->powered = false;
	}
	mutex_unlock(&chip->lock);

	return ret;
}

static ssize_t tone_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct led_classdev *cdev = dev_get_drvdata(dev);
	struct sky81296 *chip = container_of(cdev, struct sky81296, cdev);

	return sysfs_emit(buf, "%u\n", chip->tone);
}

static ssize_t tone_store(struct device *dev, struct device_attribute *attr,
			  const char *buf, size_t len)
{
	struct led_classdev *cdev = dev_get_drvdata(dev);
	struct sky81296 *chip = container_of(cdev, struct sky81296, cdev);
	unsigned int tone;
	int ret = kstrtouint(buf, 10, &tone);

	if (ret)
		return ret;
	if (tone > 100)
		return -EINVAL;
	chip->tone = tone;
	/* Apply at once if the torch is on. */
	if (cdev->brightness)
		ret = sky81296_brightness_set(cdev, cdev->brightness);
	return ret ? ret : len;
}
static DEVICE_ATTR_RW(tone);

static struct attribute *sky81296_attrs[] = {
	&dev_attr_tone.attr,
	NULL
};
ATTRIBUTE_GROUPS(sky81296);

static int sky81296_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct led_init_data init_data = {};
	struct sky81296 *chip;
	int ret;

	chip = devm_kzalloc(dev, sizeof(*chip), GFP_KERNEL);
	if (!chip)
		return -ENOMEM;

	chip->client = client;
	mutex_init(&chip->lock);
	chip->tone = 50;
	chip->warm_led = 2;
	of_property_read_u32(dev->of_node, "skyworks,warm-led", &chip->warm_led);
	if (chip->warm_led != 1 && chip->warm_led != 2)
		chip->warm_led = 2;

	chip->enable_gpio = devm_gpiod_get(dev, "enable", GPIOD_OUT_LOW);
	if (IS_ERR(chip->enable_gpio))
		return dev_err_probe(dev, PTR_ERR(chip->enable_gpio),
				     "failed to get enable gpio\n");

	chip->strobe_gpio = devm_gpiod_get_optional(dev, "flash", GPIOD_OUT_LOW);
	if (IS_ERR(chip->strobe_gpio))
		return dev_err_probe(dev, PTR_ERR(chip->strobe_gpio),
				     "failed to get flash gpio\n");

	/* Make sure the chip answers before registering an LED for it. */
	ret = sky81296_power_on(chip);
	if (ret)
		return dev_err_probe(dev, ret, "chip not responding\n");
	sky81296_brightness_set(&chip->cdev, LED_OFF);

	chip->cdev.max_brightness = SKY81296_MAX_LEVEL;
	chip->cdev.brightness_set_blocking = sky81296_brightness_set;
	chip->cdev.groups = sky81296_groups;
	init_data.fwnode = dev_fwnode(dev);
	init_data.devicename = "sky81296";
	init_data.default_label = "white:torch";

	ret = devm_led_classdev_register_ext(dev, &chip->cdev, &init_data);
	if (ret)
		return dev_err_probe(dev, ret, "failed to register LED\n");

	i2c_set_clientdata(client, chip);
	return 0;
}

static void sky81296_shutdown(struct i2c_client *client)
{
	struct sky81296 *chip = i2c_get_clientdata(client);

	if (chip)
		sky81296_brightness_set(&chip->cdev, LED_OFF);
}

static const struct of_device_id sky81296_of_match[] = {
	{ .compatible = "skyworks,sky81296" },
	{ }
};
MODULE_DEVICE_TABLE(of, sky81296_of_match);

static struct i2c_driver sky81296_driver = {
	.driver = {
		.name = "leds-sky81296",
		.of_match_table = sky81296_of_match,
	},
	.probe = sky81296_probe,
	.shutdown = sky81296_shutdown,
};
module_i2c_driver(sky81296_driver);

MODULE_DESCRIPTION("Skyworks SKY81296 flash LED driver (torch mode)");
MODULE_LICENSE("GPL");
