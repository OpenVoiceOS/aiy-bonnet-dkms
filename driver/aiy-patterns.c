// SPDX-License-Identifier: MIT OR GPL-2.0-only
/*
 * Patterns for the Google AIY Vision Bonnet: light patterns on the RGB LED of
 * the arcade button and tone patterns on the buzzer.
 *
 * The button LED is three LED class devices of the KTD2026 (ktd202x:led1 red,
 * led2 green, led3 blue). The driver finds them by name in the LED core list.
 * The buzzer is the first input device that reports EV_SND/SND_TONE, normally
 * pwm-beeper on pwm-gpio (GPIO22, see aiy-buzzer-overlay.dts). The driver
 * sends tones to it through an input handle, so /dev/input stays usable.
 *
 * The sysfs files and the pattern names are the same as in leds-sj201. The
 * ring patterns of leds-sj201 show the closest effect that one LED can make.
 */
#include <linux/ctype.h>
#include <linux/input.h>
#include <linux/ktime.h>
#include <linux/leds.h>
#include <linux/math64.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/random.h>
#include <linux/rwsem.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/workqueue.h>

/* Exported by the LED core (drivers/leds/leds.h), not in a public header. */
extern struct rw_semaphore leds_list_lock;
extern struct list_head leds_list;

#define PATTERN_FRAME_MS	40
#define SOUND_TICK_MS		10
#define PERIOD_MIN_MS		300
#define PERIOD_MAX_MS		20000
#define PERIOD_DEFAULT_MS	3000
#define SOUND_PERIOD_DEFAULT_MS	1000
#define PULSE_MIN_LEVEL		8
#define HUE_STEPS		1536	/* 6 segments of 256 */
#define STROBE_FLASH_MS		70
#define CANDLE_MIN		96
#define TWINKLE_RISE		48
#define TWINKLE_FALL		24
#define TWINKLE_ODDS		40	/* an idle LED starts a twinkle with chance 1/40 per frame */

static bool boot_animation = true;
module_param(boot_animation, bool, 0444);
MODULE_PARM_DESC(boot_animation, "Pulse the button LED from probe until userspace sets a pattern");
static uint boot_color = 0x001040;
module_param(boot_color, uint, 0444);
MODULE_PARM_DESC(boot_color, "Default pattern colour, 0xRRGGBB");
static char *led_red = "ktd202x:led1";
module_param(led_red, charp, 0444);
MODULE_PARM_DESC(led_red, "Name of the red LED class device");
static char *led_green = "ktd202x:led2";
module_param(led_green, charp, 0444);
MODULE_PARM_DESC(led_green, "Name of the green LED class device");
static char *led_blue = "ktd202x:led3";
module_param(led_blue, charp, 0444);
MODULE_PARM_DESC(led_blue, "Name of the blue LED class device");

enum aiy_pattern {
	PAT_OFF, PAT_SOLID, PAT_PULSE, PAT_SPIN, PAT_RAINBOW,
	PAT_BREATHE, PAT_HEARTBEAT, PAT_STROBE, PAT_COMET, PAT_BOUNCE, PAT_CHASE,
	PAT_DUAL_SPIN, PAT_WIPE, PAT_CANDLE, PAT_TWINKLE, PAT_RAINBOW_SPIN,
	PAT_GRADIENT, PAT_ALTERNATE, PAT_LEVEL, PAT_PROGRESS,
	PAT_COUNT
};

enum aiy_sound {
	SND_OFF, SND_BEEP, SND_CHIRP, SND_OK, SND_ERROR,
	SND_PULSE, SND_HEARTBEAT, SND_STROBE,
	SND_COUNT
};

/* (1 - cos) / 2 rising from 0 to 255 */
static const u8 breathe_lut[64] = {
	0, 0, 1, 1, 3, 4, 6, 8, 10, 13, 16, 19, 22, 26, 30, 34,
	38, 43, 48, 53, 58, 64, 69, 75, 81, 87, 93, 99, 105, 112, 118, 124,
	131, 137, 143, 150, 156, 162, 168, 174, 180, 186, 191, 197, 202, 207, 212, 217,
	221, 225, 229, 233, 236, 239, 242, 245, 247, 249, 251, 252, 254, 254, 255, 255,
};

struct aiy_patterns;

struct aiy_pattern_desc {
	const char *name;
	u32 (*render)(struct aiy_patterns *p, u32 t, u32 period);	/* returns 0xRRGGBB */
	bool animated;
};

struct aiy_sound_desc {
	const char *name;
	int (*tone)(u32 t, u32 period);	/* Hz, 0 for silence, < 0 when a one-shot ends */
	bool repeat;
};

struct aiy_patterns {
	struct mutex lock;
	struct led_classdev *rgb[3];
	struct module *owner[3];	/* the driver modules of rgb[], held while bound */
	int last[3];		/* the value last written to each LED, -1 if unknown */
	struct delayed_work pattern_work;
	enum aiy_pattern pattern;
	u32 color;		/* 0xRRGGBB */
	u32 color2;		/* 0xRRGGBB */
	u32 brightness;		/* 0..255, scales every pattern */
	u32 value;		/* 0..100, read by level and progress */
	u32 period_ms;
	u8 aux;			/* candle and twinkle state */
	bool rising;		/* twinkle is fading in */
	ktime_t pattern_start;
	struct delayed_work sound_work;
	enum aiy_sound sound;
	u32 sound_period_ms;
	int tone;		/* the tone last sent, Hz */
	ktime_t sound_start;
};

/* The buzzer input handle; beeper_lock guards the pointer. */
static struct input_handle *beeper;
static DEFINE_SPINLOCK(beeper_lock);

static int aiy_send_tone(int hz)
{
	unsigned long flags;
	int ret = -ENODEV;

	spin_lock_irqsave(&beeper_lock, flags);
	if (beeper) {
		input_inject_event(beeper, EV_SND, SND_TONE, hz);
		ret = 0;
	}
	spin_unlock_irqrestore(&beeper_lock, flags);
	return ret;
}

static bool aiy_have_beeper(void)
{
	unsigned long flags;
	bool ret;

	spin_lock_irqsave(&beeper_lock, flags);
	ret = beeper;
	spin_unlock_irqrestore(&beeper_lock, flags);
	return ret;
}

static u32 aiy_scale(u32 rgb, u32 level)
{
	return (((rgb >> 16) & 0xff) * level / 255) << 16 |
	       (((rgb >> 8) & 0xff) * level / 255) << 8 |
	       (rgb & 0xff) * level / 255;
}

/* Weight 0 gives a, 255 gives b. */
static u32 aiy_blend(u32 a, u32 b, u32 w)
{
	u32 out = 0;

	for (int shift = 16; shift >= 0; shift -= 8) {
		u32 ca = (a >> shift) & 0xff;
		u32 cb = (b >> shift) & 0xff;

		out |= ((ca * (255 - w) + cb * w) / 255) << shift;
	}
	return out;
}

/* Full-value RGB at hue 0..HUE_STEPS-1 (S = 1). */
static u32 aiy_hue_rgb(u32 hue)
{
	u32 f = hue % 256;

	switch (hue / 256) {
	case 0: return 0xff0000 | f << 8;
	case 1: return (255 - f) << 16 | 0xff00;
	case 2: return 0xff00 | f;
	case 3: return (255 - f) << 8 | 0xff;
	case 4: return f << 16 | 0xff;
	default: return 0xff0000 | (255 - f);
	}
}

/* Eased triangle over one period, 0..255. */
static u32 aiy_ease(u32 t, u32 period)
{
	u32 half = period / 2;
	u32 q = min(t < half ? t : period - t, half);

	return div_u64((u64)q * q * 255, half * half);
}

/* Fast attack, linear decay; x and len in the same unit, 0..255. */
static u32 aiy_beat(u32 x, u32 len)
{
	u32 rise = len / 6;

	if (x >= len)
		return 0;
	return x < rise ? x * 255 / rise : (len - x) * 255 / (len - rise);
}

static u32 render_off(struct aiy_patterns *p, u32 t, u32 period)
{
	return 0;
}

static u32 render_solid(struct aiy_patterns *p, u32 t, u32 period)
{
	return p->color;
}

static u32 render_pulse(struct aiy_patterns *p, u32 t, u32 period)
{
	/* the LED never goes fully dark */
	return aiy_scale(p->color, PULSE_MIN_LEVEL + aiy_ease(t, period) * (255 - PULSE_MIN_LEVEL) / 255);
}

/* A ring LED as the spinning head passes it: a flash, then a tail that fades. */
static u32 render_spin(struct aiy_patterns *p, u32 t, u32 period)
{
	return aiy_scale(p->color, aiy_beat(t * 768 / period, 256));
}

static u32 render_rainbow(struct aiy_patterns *p, u32 t, u32 period)
{
	return aiy_hue_rgb(t * HUE_STEPS / period);
}

static u32 render_breathe(struct aiy_patterns *p, u32 t, u32 period)
{
	u32 idx = t * 128 / period;	/* 0..127: rise, then fall */

	return aiy_scale(p->color, breathe_lut[idx < 64 ? idx : 127 - idx]);
}

static u32 render_heartbeat(struct aiy_patterns *p, u32 t, u32 period)
{
	u32 pm = t * 1000 / period;
	u32 level = aiy_beat(pm, 150);

	if (pm >= 200)
		level = max(level, aiy_beat(pm - 200, 150) * 3 / 4);
	return aiy_scale(p->color, level);
}

static u32 render_strobe(struct aiy_patterns *p, u32 t, u32 period)
{
	return t < STROBE_FLASH_MS ? p->color : 0;
}

/* The comet tail is longer than the spin tail. */
static u32 render_comet(struct aiy_patterns *p, u32 t, u32 period)
{
	return aiy_scale(p->color, aiy_beat(t * 512 / period, 256));
}

static u32 render_bounce(struct aiy_patterns *p, u32 t, u32 period)
{
	return aiy_scale(p->color, aiy_ease(t, period));
}

/* One LED in a chase of every third LED: four short flashes per period. */
static u32 render_chase(struct aiy_patterns *p, u32 t, u32 period)
{
	return t * 12 / period % 3 ? 0 : p->color;
}

static u32 render_dual_spin(struct aiy_patterns *p, u32 t, u32 period)
{
	return render_spin(p, t * 2 % period, period);
}

/* Sweep from color2 to color, then back. */
static u32 render_wipe(struct aiy_patterns *p, u32 t, u32 period)
{
	u32 q = t * 510 / period;	/* 0..509 */

	return aiy_blend(p->color2, p->color, q < 255 ? q : 509 - q);
}

static u32 render_candle(struct aiy_patterns *p, u32 t, u32 period)
{
	int target = CANDLE_MIN + get_random_u32_below(256 - CANDLE_MIN);

	/* move a quarter of the way to a random target each frame */
	p->aux += (target - (int)p->aux) / 4;
	return aiy_scale(p->color, p->aux);
}

static u32 render_twinkle(struct aiy_patterns *p, u32 t, u32 period)
{
	if (p->rising) {
		p->aux = min(p->aux + TWINKLE_RISE, 255);
		p->rising = p->aux < 255;
	} else if (p->aux) {
		p->aux -= min_t(u32, p->aux, TWINKLE_FALL);
	} else if (!get_random_u32_below(TWINKLE_ODDS)) {
		p->rising = true;
	}
	return aiy_blend(p->color2, p->color, p->aux);
}

/* The six hues of the rainbow arc, one after the other. */
static u32 render_rainbow_spin(struct aiy_patterns *p, u32 t, u32 period)
{
	return aiy_hue_rgb(t * 6 / period * (HUE_STEPS / 6));
}

static u32 render_gradient(struct aiy_patterns *p, u32 t, u32 period)
{
	u32 q = t * 256 / period;

	return aiy_blend(p->color, p->color2, (q < 128 ? q : 255 - q) * 2);
}

static u32 render_alternate(struct aiy_patterns *p, u32 t, u32 period)
{
	return t < period / 2 ? p->color : p->color2;
}

/* value 0 shows color2, value 100 shows color. */
static u32 render_level(struct aiy_patterns *p, u32 t, u32 period)
{
	return aiy_blend(p->color2, p->color, p->value * 255 / 100);
}

/* The level, with a slow pulse toward color on top. */
static u32 render_progress(struct aiy_patterns *p, u32 t, u32 period)
{
	u32 w = p->value * 255 / 100;

	return aiy_blend(p->color2, p->color, w + (255 - w) * aiy_ease(t, period) / 510);
}

static const struct aiy_pattern_desc patterns[] = {
	[PAT_OFF] = { "off", render_off, false },
	[PAT_SOLID] = { "solid", render_solid, false },
	[PAT_PULSE] = { "pulse", render_pulse, true },
	[PAT_SPIN] = { "spin", render_spin, true },
	[PAT_RAINBOW] = { "rainbow", render_rainbow, true },
	[PAT_BREATHE] = { "breathe", render_breathe, true },
	[PAT_HEARTBEAT] = { "heartbeat", render_heartbeat, true },
	[PAT_STROBE] = { "strobe", render_strobe, true },
	[PAT_COMET] = { "comet", render_comet, true },
	[PAT_BOUNCE] = { "bounce", render_bounce, true },
	[PAT_CHASE] = { "chase", render_chase, true },
	[PAT_DUAL_SPIN] = { "dual-spin", render_dual_spin, true },
	[PAT_WIPE] = { "wipe", render_wipe, true },
	[PAT_CANDLE] = { "candle", render_candle, true },
	[PAT_TWINKLE] = { "twinkle", render_twinkle, true },
	[PAT_RAINBOW_SPIN] = { "rainbow-spin", render_rainbow_spin, true },
	[PAT_GRADIENT] = { "gradient", render_gradient, true },
	[PAT_ALTERNATE] = { "alternate", render_alternate, true },
	[PAT_LEVEL] = { "level", render_level, false },
	[PAT_PROGRESS] = { "progress", render_progress, true },
};
static_assert(ARRAY_SIZE(patterns) == PAT_COUNT);

static int tone_off(u32 t, u32 period)
{
	return -1;
}

static int tone_beep(u32 t, u32 period)
{
	return t < 150 ? 2000 : -1;
}

/* A rising sweep, 1 kHz to 3 kHz. */
static int tone_chirp(u32 t, u32 period)
{
	return t < 160 ? 1000 + t * 2000 / 160 : -1;
}

/* Two rising notes. */
static int tone_ok(u32 t, u32 period)
{
	if (t < 80)
		return 1500;
	if (t < 120)
		return 0;
	return t < 240 ? 2000 : -1;
}

/* Two long falling notes. */
static int tone_error(u32 t, u32 period)
{
	if (t < 200)
		return 440;
	if (t < 260)
		return 0;
	return t < 560 ? 330 : -1;
}

/* A tone that glides 600 Hz to 1500 Hz and back. */
static int tone_pulse(u32 t, u32 period)
{
	return 600 + aiy_ease(t, period) * 900 / 255;
}

/* Two beeps at the times of the heartbeat light pattern. */
static int tone_heartbeat(u32 t, u32 period)
{
	u32 pm = t * 1000 / period;

	if (pm < 100)
		return 880;
	return pm >= 200 && pm < 300 ? 660 : 0;
}

static int tone_strobe(u32 t, u32 period)
{
	return t < 40 ? 3000 : 0;
}

static const struct aiy_sound_desc sounds[] = {
	[SND_OFF] = { "off", tone_off, false },
	[SND_BEEP] = { "beep", tone_beep, false },
	[SND_CHIRP] = { "chirp", tone_chirp, false },
	[SND_OK] = { "ok", tone_ok, false },
	[SND_ERROR] = { "error", tone_error, false },
	[SND_PULSE] = { "pulse", tone_pulse, true },
	[SND_HEARTBEAT] = { "heartbeat", tone_heartbeat, true },
	[SND_STROBE] = { "strobe", tone_strobe, true },
};
static_assert(ARRAY_SIZE(sounds) == SND_COUNT);

/*
 * Called with p->lock held. Skips a channel that already has its value.
 * led_set_brightness() defers a blocking (I2C) LED to the LED core workqueue.
 */
static void aiy_show(struct aiy_patterns *p, u32 rgb)
{
	rgb = aiy_scale(rgb, p->brightness);
	for (int c = 0; c < 3; c++) {
		int v = (rgb >> (16 - 8 * c)) & 0xff;

		if (v == p->last[c])
			continue;
		led_set_brightness(p->rgb[c], v);
		p->last[c] = v;
	}
}

/* A write to an LED file or a trigger changed an LED: the pattern lets go. */
static bool aiy_taken_over(const struct aiy_patterns *p)
{
	for (int c = 0; c < 3; c++)
		if (p->last[c] >= 0 && p->rgb[c]->brightness != p->last[c])
			return true;
	return false;
}

/* Draw the current frame of p->pattern. Called with p->lock held. */
static void aiy_render(struct aiy_patterns *p)
{
	u32 period = p->period_ms;
	u32 t;

	div_u64_rem(ktime_ms_delta(ktime_get(), p->pattern_start), period, &t);

	if (p->pattern != PAT_OFF && aiy_taken_over(p))
		p->pattern = PAT_OFF;
	else
		aiy_show(p, patterns[p->pattern].render(p, t, period));
}

/* Called with p->lock held. A running work instance rechecks the pattern under the lock. */
static int aiy_apply(struct aiy_patterns *p)
{
	if (patterns[p->pattern].animated) {
		mod_delayed_work(system_wq, &p->pattern_work, 0);
		return 0;
	}
	cancel_delayed_work(&p->pattern_work);
	aiy_render(p);
	return 0;
}

/* Redraw at once after a setting changed, keeping the phase. */
static int aiy_refresh(struct aiy_patterns *p)
{
	return p->pattern == PAT_OFF ? 0 : aiy_apply(p);
}

static void aiy_pattern_frame(struct work_struct *work)
{
	struct aiy_patterns *p = container_of(to_delayed_work(work), struct aiy_patterns, pattern_work);

	guard(mutex)(&p->lock);
	if (!patterns[p->pattern].animated)
		return;
	aiy_render(p);
	if (patterns[p->pattern].animated)
		schedule_delayed_work(&p->pattern_work, msecs_to_jiffies(PATTERN_FRAME_MS));
}

static void aiy_sound_tick(struct work_struct *work)
{
	struct aiy_patterns *p = container_of(to_delayed_work(work), struct aiy_patterns, sound_work);
	const struct aiy_sound_desc *s;
	u32 t;
	int hz;

	guard(mutex)(&p->lock);
	s = &sounds[p->sound];
	t = min_t(s64, ktime_ms_delta(ktime_get(), p->sound_start), U32_MAX);
	if (s->repeat)
		t %= p->sound_period_ms;
	hz = s->tone(t, p->sound_period_ms);
	if (hz < 0) {
		p->sound = SND_OFF;
		hz = 0;
	}
	if (hz != p->tone && !aiy_send_tone(hz))
		p->tone = hz;
	if (p->sound != SND_OFF)
		schedule_delayed_work(&p->sound_work, msecs_to_jiffies(SOUND_TICK_MS));
}

static ssize_t pattern_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct aiy_patterns *p = dev_get_drvdata(dev);

	guard(mutex)(&p->lock);
	return sysfs_emit(buf, "%s\n", patterns[p->pattern].name);
}

static ssize_t pattern_store(struct device *dev, struct device_attribute *attr,
			     const char *buf, size_t count)
{
	struct aiy_patterns *p = dev_get_drvdata(dev);
	int pat;
	int ret;

	for (pat = 0; pat < PAT_COUNT; pat++)
		if (sysfs_streq(buf, patterns[pat].name))
			break;
	if (pat == PAT_COUNT)
		return -EINVAL;
	guard(mutex)(&p->lock);
	if (pat != p->pattern) {
		p->pattern = pat;
		p->pattern_start = ktime_get();
		p->aux = 0;
		p->rising = false;
	}
	/* Take the LEDs back: write every channel on the next frame. */
	for (int c = 0; c < 3; c++)
		p->last[c] = -1;
	ret = aiy_apply(p);
	return ret ?: count;
}

static ssize_t patterns_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	int len = 0;

	for (int i = 0; i < PAT_COUNT; i++)
		len += sysfs_emit_at(buf, len, "%s%s", i ? " " : "", patterns[i].name);
	return len + sysfs_emit_at(buf, len, "\n");
}

static int aiy_parse_rgb(const char *buf, size_t count, u32 *rgb)
{
	char tmp[16];
	char *s;

	if (count >= sizeof(tmp))
		return -EINVAL;
	memcpy(tmp, buf, count);
	tmp[count] = 0;
	s = strim(tmp);
	if (s[0] == '#')
		s++;
	else if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
		s += 2;
	if (strlen(s) != 6)
		return -EINVAL;
	for (int i = 0; i < 6; i++)
		if (!isxdigit(s[i]))
			return -EINVAL;
	return kstrtou32(s, 16, rgb);
}

static ssize_t aiy_store_color(struct device *dev, const char *buf, size_t count, bool second)
{
	struct aiy_patterns *p = dev_get_drvdata(dev);
	u32 color;
	int ret;

	ret = aiy_parse_rgb(buf, count, &color);
	if (ret)
		return ret;
	guard(mutex)(&p->lock);
	if (second)
		p->color2 = color;
	else
		p->color = color;
	ret = aiy_refresh(p);
	return ret ?: count;
}

static ssize_t pattern_color_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct aiy_patterns *p = dev_get_drvdata(dev);

	guard(mutex)(&p->lock);
	return sysfs_emit(buf, "%06x\n", p->color);
}

static ssize_t pattern_color_store(struct device *dev, struct device_attribute *attr,
				   const char *buf, size_t count)
{
	return aiy_store_color(dev, buf, count, false);
}

static ssize_t pattern_color2_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct aiy_patterns *p = dev_get_drvdata(dev);

	guard(mutex)(&p->lock);
	return sysfs_emit(buf, "%06x\n", p->color2);
}

static ssize_t pattern_color2_store(struct device *dev, struct device_attribute *attr,
				    const char *buf, size_t count)
{
	return aiy_store_color(dev, buf, count, true);
}

static ssize_t pattern_brightness_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct aiy_patterns *p = dev_get_drvdata(dev);

	guard(mutex)(&p->lock);
	return sysfs_emit(buf, "%u\n", p->brightness);
}

static ssize_t pattern_brightness_store(struct device *dev, struct device_attribute *attr,
					const char *buf, size_t count)
{
	struct aiy_patterns *p = dev_get_drvdata(dev);
	u32 brightness;
	int ret;

	ret = kstrtou32(buf, 10, &brightness);
	if (ret)
		return ret;
	if (brightness > 255)
		return -EINVAL;
	guard(mutex)(&p->lock);
	p->brightness = brightness;
	ret = aiy_refresh(p);
	return ret ?: count;
}

static ssize_t pattern_value_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct aiy_patterns *p = dev_get_drvdata(dev);

	guard(mutex)(&p->lock);
	return sysfs_emit(buf, "%u\n", p->value);
}

static ssize_t pattern_value_store(struct device *dev, struct device_attribute *attr,
				   const char *buf, size_t count)
{
	struct aiy_patterns *p = dev_get_drvdata(dev);
	u32 value;
	int ret;

	ret = kstrtou32(buf, 10, &value);
	if (ret)
		return ret;
	if (value > 100)
		return -EINVAL;
	guard(mutex)(&p->lock);
	p->value = value;
	ret = aiy_refresh(p);
	return ret ?: count;
}

static ssize_t pattern_period_ms_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct aiy_patterns *p = dev_get_drvdata(dev);

	guard(mutex)(&p->lock);
	return sysfs_emit(buf, "%u\n", p->period_ms);
}

static ssize_t pattern_period_ms_store(struct device *dev, struct device_attribute *attr,
				       const char *buf, size_t count)
{
	struct aiy_patterns *p = dev_get_drvdata(dev);
	u32 period;
	int ret;

	ret = kstrtou32(buf, 10, &period);
	if (ret)
		return ret;
	guard(mutex)(&p->lock);
	p->period_ms = clamp(period, PERIOD_MIN_MS, PERIOD_MAX_MS);
	p->pattern_start = ktime_get();
	return count;
}

static ssize_t sound_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct aiy_patterns *p = dev_get_drvdata(dev);

	guard(mutex)(&p->lock);
	return sysfs_emit(buf, "%s\n", sounds[p->sound].name);
}

static ssize_t sound_store(struct device *dev, struct device_attribute *attr,
			   const char *buf, size_t count)
{
	struct aiy_patterns *p = dev_get_drvdata(dev);
	int snd;

	for (snd = 0; snd < SND_COUNT; snd++)
		if (sysfs_streq(buf, sounds[snd].name))
			break;
	if (snd == SND_COUNT)
		return -EINVAL;
	if (!aiy_have_beeper())
		return -ENODEV;
	guard(mutex)(&p->lock);
	/* A one-shot sound starts again on each write. */
	p->sound = snd;
	p->sound_start = ktime_get();
	mod_delayed_work(system_wq, &p->sound_work, 0);
	return count;
}

static ssize_t sounds_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	int len = 0;

	for (int i = 0; i < SND_COUNT; i++)
		len += sysfs_emit_at(buf, len, "%s%s", i ? " " : "", sounds[i].name);
	return len + sysfs_emit_at(buf, len, "\n");
}

static ssize_t sound_period_ms_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct aiy_patterns *p = dev_get_drvdata(dev);

	guard(mutex)(&p->lock);
	return sysfs_emit(buf, "%u\n", p->sound_period_ms);
}

static ssize_t sound_period_ms_store(struct device *dev, struct device_attribute *attr,
				     const char *buf, size_t count)
{
	struct aiy_patterns *p = dev_get_drvdata(dev);
	u32 period;
	int ret;

	ret = kstrtou32(buf, 10, &period);
	if (ret)
		return ret;
	guard(mutex)(&p->lock);
	p->sound_period_ms = clamp(period, PERIOD_MIN_MS, PERIOD_MAX_MS);
	p->sound_start = ktime_get();
	return count;
}

/*
 * Boot and shutdown stages, written by the units aiy-stage@.service. A boot
 * stage changes the LED only while it shows a boot pattern, so a late stage
 * does not hide a state that userspace set.
 */
static const struct {
	const char *name;
	enum aiy_pattern pattern;
	u32 color, color2, value, period_ms;
	bool always;
} stages[] = {
	{ "local-fs", PAT_PROGRESS, 0x0040ff, 0x000008, 20, 1500 },
	{ "sysinit", PAT_PROGRESS, 0x0040ff, 0x000008, 40, 1500 },
	{ "basic", PAT_PROGRESS, 0x0040ff, 0x000008, 55, 1500 },
	{ "network-online", PAT_PROGRESS, 0x00c0c0, 0x000008, 75, 1500 },
	{ "multi-user", PAT_PROGRESS, 0x00c0c0, 0x000008, 90, 1500 },
	{ "ready", PAT_PROGRESS, 0x00c000, 0x000008, 100, 1500 },
	{ "shutdown", PAT_WIPE, 0xffa000, 0x000000, 0, 2000, true },
};

static ssize_t stage_store(struct device *dev, struct device_attribute *attr,
			   const char *buf, size_t count)
{
	struct aiy_patterns *p = dev_get_drvdata(dev);
	int i;

	for (i = 0; i < ARRAY_SIZE(stages); i++)
		if (sysfs_streq(buf, stages[i].name))
			break;
	if (i == ARRAY_SIZE(stages))
		return -EINVAL;

	guard(mutex)(&p->lock);
	if (!stages[i].always && p->pattern != PAT_PULSE &&
	    p->pattern != PAT_BREATHE && p->pattern != PAT_PROGRESS)
		return count;
	if (p->pattern != stages[i].pattern) {
		p->pattern = stages[i].pattern;
		p->pattern_start = ktime_get();
	}
	p->color = stages[i].color;
	p->color2 = stages[i].color2;
	p->value = stages[i].value;
	p->period_ms = stages[i].period_ms;
	return aiy_apply(p) ?: count;
}

static DEVICE_ATTR_RW(pattern);
static DEVICE_ATTR_WO(stage);
static DEVICE_ATTR_RO(patterns);
static DEVICE_ATTR_RW(pattern_color);
static DEVICE_ATTR_RW(pattern_color2);
static DEVICE_ATTR_RW(pattern_brightness);
static DEVICE_ATTR_RW(pattern_value);
static DEVICE_ATTR_RW(pattern_period_ms);
static DEVICE_ATTR_RW(sound);
static DEVICE_ATTR_RO(sounds);
static DEVICE_ATTR_RW(sound_period_ms);

static struct attribute *aiy_attrs[] = {
	&dev_attr_pattern.attr,
	&dev_attr_stage.attr,
	&dev_attr_patterns.attr,
	&dev_attr_pattern_color.attr,
	&dev_attr_pattern_color2.attr,
	&dev_attr_pattern_brightness.attr,
	&dev_attr_pattern_value.attr,
	&dev_attr_pattern_period_ms.attr,
	&dev_attr_sound.attr,
	&dev_attr_sounds.attr,
	&dev_attr_sound_period_ms.attr,
	NULL
};
ATTRIBUTE_GROUPS(aiy);

/* Finds an LED class device by name and holds its driver module. */
static struct led_classdev *aiy_get_led(const char *name, struct module **owner)
{
	struct led_classdev *cdev, *found = NULL;

	down_read(&leds_list_lock);
	list_for_each_entry(cdev, &leds_list, node) {
		struct device *parent = cdev->dev->parent;

		/* cdev->name is NULL for an LED registered with init_data; the device name is always set. */
		if (strcmp(dev_name(cdev->dev), name))
			continue;
		if (parent && parent->driver && try_module_get(parent->driver->owner)) {
			*owner = parent->driver->owner;
			found = cdev;
		}
		break;
	}
	up_read(&leds_list_lock);
	return found;
}

static void aiy_put_leds(void *data)
{
	struct aiy_patterns *p = data;

	for (int c = 0; c < 3; c++)
		if (p->rgb[c])
			module_put(p->owner[c]);
}

static void aiy_stop(void *data)
{
	struct aiy_patterns *p = data;

	scoped_guard(mutex, &p->lock) {
		p->pattern = PAT_OFF;
		p->sound = SND_OFF;
	}
	cancel_delayed_work_sync(&p->pattern_work);
	cancel_delayed_work_sync(&p->sound_work);
	guard(mutex)(&p->lock);
	for (int c = 0; c < 3; c++)
		p->last[c] = -1;
	aiy_show(p, 0);
	aiy_send_tone(0);
	p->tone = 0;
}

static int aiy_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	const char *names[3] = { led_red, led_green, led_blue };
	struct aiy_patterns *p;
	int ret;

	p = devm_kzalloc(dev, sizeof(*p), GFP_KERNEL);
	if (!p)
		return -ENOMEM;
	mutex_init(&p->lock);
	INIT_DELAYED_WORK(&p->pattern_work, aiy_pattern_frame);
	INIT_DELAYED_WORK(&p->sound_work, aiy_sound_tick);
	p->color = boot_color & 0xffffff;
	p->brightness = 255;
	p->period_ms = PERIOD_DEFAULT_MS;
	p->sound_period_ms = SOUND_PERIOD_DEFAULT_MS;
	for (int c = 0; c < 3; c++)
		p->last[c] = -1;
	platform_set_drvdata(pdev, p);

	ret = devm_add_action(dev, aiy_put_leds, p);
	if (ret)
		return ret;
	for (int c = 0; c < 3; c++) {
		p->rgb[c] = aiy_get_led(names[c], &p->owner[c]);
		if (!p->rgb[c])
			return dev_err_probe(dev, -EPROBE_DEFER, "LED %s not found\n", names[c]);
	}

	/* Runs before aiy_put_leds at removal. */
	ret = devm_add_action_or_reset(dev, aiy_stop, p);
	if (ret)
		return ret;

	if (boot_animation) {
		guard(mutex)(&p->lock);
		p->pattern = PAT_PULSE;
		p->pattern_start = ktime_get();
		aiy_apply(p);
	}
	dev_info(dev, "button LED %s %s %s, buzzer %s\n", names[0], names[1], names[2],
		 aiy_have_beeper() ? "found" : "not found yet");
	return 0;
}

/* At reboot and power-off the kernel calls no remove, so turn everything off here. */
static void aiy_platform_shutdown(struct platform_device *pdev)
{
	aiy_stop(platform_get_drvdata(pdev));
}

static const struct of_device_id aiy_of_match[] = {
	{ .compatible = "openvoiceos,aiy-patterns" },
	{ }
};
MODULE_DEVICE_TABLE(of, aiy_of_match);

static struct platform_driver aiy_driver = {
	.probe = aiy_probe,
	.shutdown = aiy_platform_shutdown,
	.driver = {
		.name = "aiy-patterns",
		.of_match_table = aiy_of_match,
		.dev_groups = aiy_groups,
	},
};

static int aiy_beeper_connect(struct input_handler *handler, struct input_dev *dev,
			      const struct input_device_id *id)
{
	struct input_handle *handle;
	unsigned long flags;
	int ret;

	spin_lock_irqsave(&beeper_lock, flags);
	ret = beeper ? -EBUSY : 0;
	spin_unlock_irqrestore(&beeper_lock, flags);
	if (ret)
		return ret;

	handle = kzalloc(sizeof(*handle), GFP_KERNEL);
	if (!handle)
		return -ENOMEM;
	handle->dev = dev;
	handle->handler = handler;
	handle->name = "aiy-patterns";
	ret = input_register_handle(handle);
	if (ret) {
		kfree(handle);
		return ret;
	}
	spin_lock_irqsave(&beeper_lock, flags);
	beeper = handle;
	spin_unlock_irqrestore(&beeper_lock, flags);
	return 0;
}

static void aiy_beeper_disconnect(struct input_handle *handle)
{
	unsigned long flags;

	spin_lock_irqsave(&beeper_lock, flags);
	if (beeper == handle)
		beeper = NULL;
	spin_unlock_irqrestore(&beeper_lock, flags);
	input_unregister_handle(handle);
	kfree(handle);
}

static const struct input_device_id aiy_beeper_ids[] = {
	{
		.flags = INPUT_DEVICE_ID_MATCH_EVBIT | INPUT_DEVICE_ID_MATCH_SNDBIT,
		.evbit = { BIT_MASK(EV_SND) },
		.sndbit = { BIT_MASK(SND_TONE) },
	},
	{ }
};

static struct input_handler aiy_beeper_handler = {
	.connect = aiy_beeper_connect,
	.disconnect = aiy_beeper_disconnect,
	.name = "aiy-patterns",
	.id_table = aiy_beeper_ids,
};

static int __init aiy_init(void)
{
	int ret = input_register_handler(&aiy_beeper_handler);

	if (ret)
		return ret;
	ret = platform_driver_register(&aiy_driver);
	if (ret)
		input_unregister_handler(&aiy_beeper_handler);
	return ret;
}
module_init(aiy_init);

static void __exit aiy_exit(void)
{
	platform_driver_unregister(&aiy_driver);
	input_unregister_handler(&aiy_beeper_handler);
}
module_exit(aiy_exit);

MODULE_DESCRIPTION("Light and tone patterns for the Google AIY Vision Bonnet button LED and buzzer");
MODULE_SOFTDEP("pre: leds-ktd202x");
MODULE_LICENSE("Dual MIT/GPL");
