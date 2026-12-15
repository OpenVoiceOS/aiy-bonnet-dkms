// SPDX-License-Identifier: MIT OR GPL-2.0-only
/*
 * Patterns for the Google AIY Vision Bonnet: light patterns on the RGB LED of
 * the arcade button and tone patterns on the buzzer.
 *
 * The button LED is three LED class devices of the KTD2026 (ktd202x:led1 red,
 * led2 green, led3 blue). The driver finds them by name in the LED core list.
 * The buzzer is the PWM of the node "openvoiceos,aiy-buzzer" (pwm-gpio on
 * GPIO22, see aiy-buzzer-overlay.dts). The driver sets the period and the duty
 * of the PWM itself, so the module option "volume" can change the loudness.
 *
 * The driver also registers an ALSA card with one MIDI output port that plays
 * notes on the buzzer (see the MIDI section below).
 *
 * The sysfs files and the pattern names are the same as in leds-sj201. The
 * ring patterns of leds-sj201 show the closest effect that one LED can make.
 */
#include <linux/ctype.h>
#include <linux/hrtimer.h>
#include <linux/ktime.h>
#include <linux/leds.h>
#include <linux/math64.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pwm.h>
#include <linux/random.h>
#include <linux/rwsem.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/workqueue.h>
#include <sound/control.h>
#include <sound/core.h>
#include <sound/rawmidi.h>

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
static char *led_front = "ktd202x:led4";
module_param(led_front, charp, 0444);
MODULE_PARM_DESC(led_front, "Name of the single-colour front LED class device");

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
struct aiy_say;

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
	bool single;		/* the front lane: rgb[0] only, shows the luminance */
	struct aiy_patterns *front;	/* the front LED lane, NULL when absent; uses its own lock */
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
	bool sound_new;		/* the first tick sets sound_start */
	ktime_t sound_start;
	struct delayed_work stage_work;
	unsigned long stages_queued;	/* bit i: stage i was written and waits */
	int stage_shown;	/* index of the stage on the LED, -1 for none */
	unsigned long stage_hold_end;	/* jiffies */
	bool stage_idle_armed;
	bool chirped;		/* the boot chirp played */
	bool stopped;
	struct device *dev;
	struct work_struct midi_work;
	struct platform_device *midi_child;
	struct snd_card *midi_card;
	struct aiy_say *say;
};

/* The buzzer PWM; buzzer_lock guards the pointer and the PWM state. */
static struct pwm_device *buzzer;
static DEFINE_SPINLOCK(buzzer_lock);

/* Initial values of the mixer controls. The mixer card has the live values. */
static unsigned int volume = 50;
module_param(volume, uint, 0444);
MODULE_PARM_DESC(volume, "Initial melody volume, 0-100; the duty cycle is volume/2 percent");

static unsigned int drum_volume = 50;
module_param(drum_volume, uint, 0444);
MODULE_PARM_DESC(drum_volume, "Initial volume of the MIDI drum effects, 0-100");

/* Mixer state: index 0 melody and all non-MIDI tones, index 1 drums. */
static int vol[2] = { 50, 50 };
static bool melody_on = true;
static bool speaking;	/* speech owns the buzzer; guarded by buzzer_lock */

static bool midi_drums;
module_param(midi_drums, bool, 0644);
MODULE_PARM_DESC(midi_drums, "Play channel 10 as drum effects on the buzzer");

enum { MIDI_LED_OFF, MIDI_LED_NOTE, MIDI_LED_CHANNEL };
static const char * const midi_led_modes[] = { "off", "note", "channel" };
static uint midi_led;

/*
 * The pwm-gpio chip is atomic, so the hrtimers of the MIDI synth can call this.
 * While speech owns the buzzer, only speech tones go through.
 */
static int aiy_send_tone(int hz, bool drum, bool say)
{
	struct pwm_state state;
	unsigned long flags;
	int ret = -ENODEV;

	spin_lock_irqsave(&buzzer_lock, flags);
	if (speaking && !say) {
		ret = -EBUSY;
	} else if (buzzer) {
		pwm_init_state(buzzer, &state);
		state.enabled = hz > 0;
		if (hz > 0) {
			int ch = drum;

			state.period = NSEC_PER_SEC / hz;
			state.duty_cycle = (drum ? READ_ONCE(midi_drums) : READ_ONCE(melody_on)) ?
				div_u64((u64)state.period * READ_ONCE(vol[ch]), 200) : 0;
		}
		ret = pwm_apply_atomic(buzzer, &state);
	}
	spin_unlock_irqrestore(&buzzer_lock, flags);
	return ret;
}

static void aiy_set_speaking(bool on)
{
	unsigned long flags;

	spin_lock_irqsave(&buzzer_lock, flags);
	speaking = on;
	spin_unlock_irqrestore(&buzzer_lock, flags);
}

static bool aiy_have_beeper(void)
{
	unsigned long flags;
	bool ret;

	spin_lock_irqsave(&buzzer_lock, flags);
	ret = buzzer;
	spin_unlock_irqrestore(&buzzer_lock, flags);
	return ret;
}

static void aiy_buzzer_forget(void *data)
{
	unsigned long flags;

	spin_lock_irqsave(&buzzer_lock, flags);
	buzzer = NULL;
	spin_unlock_irqrestore(&buzzer_lock, flags);
}

/* Takes the PWM of the buzzer node. No node means no buzzer. */
static int aiy_buzzer_get(struct device *dev)
{
	struct device_node *np = of_find_compatible_node(NULL, NULL, "openvoiceos,aiy-buzzer");
	struct pwm_device *pwm;
	unsigned long flags;
	int ret;

	if (!np)
		return 0;
	pwm = devm_fwnode_pwm_get(dev, of_fwnode_handle(np), NULL);
	of_node_put(np);
	if (IS_ERR(pwm))
		return dev_err_probe(dev, PTR_ERR(pwm), "buzzer PWM\n");
	if (pwm_might_sleep(pwm)) {
		dev_warn(dev, "buzzer PWM chip sleeps, no buzzer\n");
		return 0;
	}
	/* Runs after aiy_stop at removal, and before the PWM is released. */
	ret = devm_add_action_or_reset(dev, aiy_buzzer_forget, NULL);
	if (ret)
		return ret;
	spin_lock_irqsave(&buzzer_lock, flags);
	buzzer = pwm;
	spin_unlock_irqrestore(&buzzer_lock, flags);
	return 0;
}

static u32 aiy_scale(u32 rgb, u32 level)
{
	return (((rgb >> 16) & 0xff) * level / 255) << 16 |
	       (((rgb >> 8) & 0xff) * level / 255) << 8 |
	       (rgb & 0xff) * level / 255;
}

/* One step of the 16-bit LFSR that makes noise: a pitch in lo..hi-1. */
static int aiy_noise_hz(u16 *lfsr, int lo, int hi)
{
	u16 l = *lfsr;

	*lfsr = l >> 1 | ((l ^ l >> 2 ^ l >> 3 ^ l >> 5) & 1) << 15;
	return lo + *lfsr % (hi - lo);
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
 * Called with p->lock held, so the caller may sleep. The front lane shows the
 * luminance of the colour. Skips a channel that already has its value. last[]
 * holds only a value that the LED accepted: after a failed write the next frame
 * sends the channel again.
 */
static void aiy_led_write(struct aiy_patterns *p, int c, int v)
{
	if (v == p->last[c])
		return;
	if (led_set_brightness_sync(p->rgb[c], v)) {
		/* The LED core stored v; restore it so aiy_taken_over() sees no foreign write. */
		p->rgb[c]->brightness = p->last[c] < 0 ? 0 : p->last[c];
		return;
	}
	p->last[c] = v;
}

static void aiy_show(struct aiy_patterns *p, u32 rgb)
{
	rgb = aiy_scale(rgb, p->brightness);
	if (p->single) {
		/* integer Rec. 601 luma of the scaled colour */
		aiy_led_write(p, 0, (77 * (rgb >> 16 & 0xff) + 151 * (rgb >> 8 & 0xff) + 28 * (rgb & 0xff)) >> 8);
		return;
	}
	for (int c = 0; c < 3; c++)
		aiy_led_write(p, c, (rgb >> (16 - 8 * c)) & 0xff);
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
	/* A late first tick under load must not skip a short sound. */
	if (p->sound_new) {
		p->sound_start = ktime_get();
		p->sound_new = false;
	}
	s = &sounds[p->sound];
	t = min_t(s64, ktime_ms_delta(ktime_get(), p->sound_start), U32_MAX);
	if (s->repeat)
		t %= p->sound_period_ms;
	hz = s->tone(t, p->sound_period_ms);
	if (hz < 0) {
		p->sound = SND_OFF;
		hz = 0;
	}
	if (hz != p->tone && !aiy_send_tone(hz, false, false))
		p->tone = hz;
	if (p->sound != SND_OFF)
		schedule_delayed_work(&p->sound_work, msecs_to_jiffies(SOUND_TICK_MS));
}

static ssize_t lane_pattern_show(struct aiy_patterns *p, char *buf)
{
	guard(mutex)(&p->lock);
	return sysfs_emit(buf, "%s\n", patterns[p->pattern].name);
}

static ssize_t lane_pattern_store(struct aiy_patterns *p, const char *buf, size_t count)
{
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

static ssize_t lane_brightness_show(struct aiy_patterns *p, char *buf)
{
	guard(mutex)(&p->lock);
	return sysfs_emit(buf, "%u\n", p->brightness);
}

static ssize_t lane_brightness_store(struct aiy_patterns *p, const char *buf, size_t count)
{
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

static ssize_t lane_value_show(struct aiy_patterns *p, char *buf)
{
	guard(mutex)(&p->lock);
	return sysfs_emit(buf, "%u\n", p->value);
}

static ssize_t lane_value_store(struct aiy_patterns *p, const char *buf, size_t count)
{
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

static ssize_t lane_period_show(struct aiy_patterns *p, char *buf)
{
	guard(mutex)(&p->lock);
	return sysfs_emit(buf, "%u\n", p->period_ms);
}

static ssize_t lane_period_store(struct aiy_patterns *p, const char *buf, size_t count)
{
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

/* The button LED lane is the driver data; the front lane hangs off it. */
#define AIY_LANE_ATTR(_attr, _lane, _front) \
static ssize_t _attr##_show(struct device *dev, struct device_attribute *attr, char *buf) \
{ \
	struct aiy_patterns *p = dev_get_drvdata(dev); \
	return lane_##_lane##_show(_front ? p->front : p, buf); \
} \
static ssize_t _attr##_store(struct device *dev, struct device_attribute *attr, \
			     const char *buf, size_t count) \
{ \
	struct aiy_patterns *p = dev_get_drvdata(dev); \
	return lane_##_lane##_store(_front ? p->front : p, buf, count); \
}

AIY_LANE_ATTR(pattern, pattern, false)
AIY_LANE_ATTR(pattern_brightness, brightness, false)
AIY_LANE_ATTR(pattern_value, value, false)
AIY_LANE_ATTR(pattern_period_ms, period, false)
AIY_LANE_ATTR(front_pattern, pattern, true)
AIY_LANE_ATTR(front_brightness, brightness, true)
AIY_LANE_ATTR(front_value, value, true)
AIY_LANE_ATTR(front_period_ms, period, true)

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
	p->sound_new = true;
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
 * Boot and shutdown stages, written by aiy-stage@.service and
 * aiy-stage-ready.service. A boot
 * stage changes the LED only while it shows a boot pattern, so a late stage
 * does not hide a state that userspace set. The stage index only grows.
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

#define STAGE_READY		5
#define STAGE_HOLD_MS		1500	/* each stage stays visible at least this long */
#define STAGE_IDLE_MS		60000	/* LED off this long after ready */

/* Caller holds p->lock. */
static void aiy_show_stage(struct aiy_patterns *p, int i)
{
	p->stage_shown = i;
	if (!stages[i].always && p->pattern != PAT_PULSE &&
	    p->pattern != PAT_BREATHE && p->pattern != PAT_PROGRESS)
		return;
	if (p->pattern != stages[i].pattern) {
		p->pattern = stages[i].pattern;
		p->pattern_start = ktime_get();
	}
	p->color = stages[i].color;
	p->color2 = stages[i].color2;
	p->value = stages[i].value;
	p->period_ms = stages[i].period_ms;
	aiy_apply(p);
}

static unsigned long aiy_stage_delay(struct aiy_patterns *p)
{
	return time_after(p->stage_hold_end, jiffies) ? p->stage_hold_end - jiffies : 0;
}

/*
 * Shows the queued stages in order and holds each STAGE_HOLD_MS, so that a
 * fast boot still shows every stage. The LED goes off STAGE_IDLE_MS after
 * "ready".
 */
static void aiy_stage_next(struct work_struct *work)
{
	struct aiy_patterns *p = container_of(to_delayed_work(work), struct aiy_patterns,
					      stage_work);
	int i;

	guard(mutex)(&p->lock);
	if (p->stopped)
		return;
	if (p->stages_queued) {
		if (aiy_stage_delay(p)) {
			schedule_delayed_work(&p->stage_work, aiy_stage_delay(p));
			return;
		}
		i = __ffs(p->stages_queued);
		p->stages_queued &= ~BIT(i);
		aiy_show_stage(p, i);
		if (i == STAGE_READY && !p->chirped && aiy_have_beeper()) {
			/* One short chirp per boot when the system is up. */
			p->chirped = true;
			p->sound = SND_CHIRP;
			p->sound_new = true;
			mod_delayed_work(system_wq, &p->sound_work, 0);
		}
		p->stage_hold_end = jiffies + msecs_to_jiffies(STAGE_HOLD_MS);
		schedule_delayed_work(&p->stage_work, msecs_to_jiffies(STAGE_HOLD_MS));
	} else if (p->stage_shown == STAGE_READY && !p->stage_idle_armed) {
		p->stage_idle_armed = true;
		schedule_delayed_work(&p->stage_work, msecs_to_jiffies(STAGE_IDLE_MS));
	} else if (p->stage_shown == STAGE_READY && p->pattern == PAT_PROGRESS) {
		p->pattern = PAT_OFF;
		aiy_apply(p);
	}
}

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
	if (stages[i].always) {
		/* Shutdown shows at once and ends the queue. */
		p->stages_queued = 0;
		cancel_delayed_work(&p->stage_work);
		aiy_show_stage(p, i);
		return count;
	}
	/* Stages only move forward. */
	if (i > p->stage_shown) {
		p->stages_queued |= BIT(i);
		p->stage_idle_armed = false;
		mod_delayed_work(system_wq, &p->stage_work, aiy_stage_delay(p));
	}
	return count;
}

/* The last stage that the driver processed, or "none". It may not have reached the LED. */
static ssize_t stage_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct aiy_patterns *p = dev_get_drvdata(dev);

	guard(mutex)(&p->lock);
	return sysfs_emit(buf, "%s\n", p->stage_shown < 0 ? "none" : stages[p->stage_shown].name);
}

/*
 * The colours that the driver last sent: the button LED as RRGGBB, then the
 * front LED (when present) as its brightness in all three channels.
 */
static ssize_t frame_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct aiy_patterns *p = dev_get_drvdata(dev);
	ssize_t len;

	scoped_guard(mutex, &p->lock)
		len = sysfs_emit(buf, "%02x%02x%02x", max(p->last[0], 0), max(p->last[1], 0),
				 max(p->last[2], 0));
	if (p->front) {
		guard(mutex)(&p->front->lock);
		len += sysfs_emit_at(buf, len, " %02x%02x%02x", max(p->front->last[0], 0),
				     max(p->front->last[0], 0), max(p->front->last[0], 0));
	}
	return len + sysfs_emit_at(buf, len, "\n");
}

/*
 * Speech: the text becomes a list of segments, and one hrtimer plays them.
 * Vowel groups chirp on the melody channel. Consonants are noise or a hum on
 * the drum channel. While a text plays, MIDI and sound tones do not reach the buzzer.
 */
#define SAY_MAX_TEXT	256
#define SAY_MAX_SEG	(2 * SAY_MAX_TEXT + 8)	/* a delimiter makes at most two segments */
#define SAY_NOISE_US	700
#define SAY_GLIDE_US	2000
#define SAY_TRILL_US	10000

enum say_kind { SAY_REST, SAY_GLIDE, SAY_TRILL, SAY_NOISE, SAY_HUM };

struct say_seg {
	u8 kind;
	u8 vowel;	/* 0..5 for the hue in note mode */
	u8 word;	/* word number mod 16 for the hue in channel mode */
	u16 ms;
	u16 hz0, hz1;
};

struct aiy_say {
	struct aiy_patterns *p;
	struct mutex write_lock;	/* one text is parsed at a time */
	spinlock_t lock;		/* guards everything below; the timer takes it */
	struct hrtimer timer;
	struct work_struct led_work;	/* the LED needs p->lock, a mutex */
	u32 led;
	char text[SAY_MAX_TEXT + 1];	/* the last text written; guarded by write_lock */
	size_t text_len;
	bool active;
	int n, i;			/* segments, and the one that plays */
	u32 t_us;			/* time played of segment i */
	u16 lfsr;
	struct say_seg seg[SAY_MAX_SEG];
};

static const char say_vowels[] = "aeiouy";
static const u16 say_vowel_hz[] = { 1500, 2000, 2600, 1100, 800, 2300 };

static u32 say_mix(u32 h, u32 k)
{
	h ^= k * 0x9e3779b1;
	h ^= h >> 15;
	h *= 2246822519U;
	return h ^ h >> 13;
}

static void say_add(struct aiy_say *s, enum say_kind kind, u32 ms, u32 hz0, u32 hz1,
		    u8 vowel, u8 word)
{
	s->seg[s->n++] = (struct say_seg){ kind, vowel, word, ms, hz0, hz1 };
}

/* A gap does not stack on another gap, and does not start the text. */
static void say_gap(struct aiy_say *s, u32 ms)
{
	if (!s->n)
		return;
	if (s->seg[s->n - 1].kind == SAY_REST)
		s->seg[s->n - 1].ms = max_t(u32, s->seg[s->n - 1].ms, ms);
	else
		say_add(s, SAY_REST, ms, 0, 0, 0, 0);
}

/*
 * Caller holds write_lock and the timer is stopped. Keeps ASCII letters,
 * lowercased, and the marks , . ; : ? !; every other space is one space,
 * and every other byte is dropped.
 */
static size_t say_clean(char *out, const char *buf, size_t len)
{
	size_t n = 0;

	for (size_t i = 0; i < len; i++) {
		u8 c = buf[i];

		if (c >= 'A' && c <= 'Z')
			c |= 0x20;
		if (c == '\t' || c == '\r' || c == '\n')
			c = ' ';
		if ((c >= 'a' && c <= 'z') || (c && strchr(" ,.;:?!", c)))
			out[n++] = c;
	}
	out[n] = 0;
	return n;
}

static void say_parse(struct aiy_say *s, const char *buf, size_t len)
{
	char txt[SAY_MAX_TEXT + 1];
	size_t n = say_clean(txt, buf, len), i = 0;
	u8 word = 0;

	s->n = 0;
	while (i < n) {
		u32 h = 2166136261U, k = 0;
		size_t end = i;

		switch (txt[i]) {
		case ' ':
			say_gap(s, 40);
			break;
		case ',':
			say_gap(s, 120);
			break;
		case '.': case ';': case ':':
			say_gap(s, 250);
			break;
		case '?':
			say_add(s, SAY_GLIDE, 180, 900, 2700, 2, word);
			say_gap(s, 250);
			break;
		case '!':
			say_add(s, SAY_TRILL, 100, 2400, 3200, 1, word);
			say_gap(s, 250);
			break;
		default:
			/* A word: the hash of its letters seeds every sound in it. */
			while (end < n && txt[end] >= 'a')
				h = (h ^ txt[end++]) * 16777619U;
		}
		if (end == i) {
			i++;
			continue;
		}
		while (i < end) {
			u32 g = say_mix(h, k++);
			const char *v = strchr(say_vowels, txt[i]);

			if (v) {
				u32 hz = say_vowel_hz[v - say_vowels] * (900 + g % 200) / 1000;
				u32 ms = 60 + (g >> 8) % 81;
				u8 vowel = v - say_vowels;

				for (i++; i < end && strchr(say_vowels, txt[i]); i++)
					ms += 10;
				ms = min(ms, 140U);
				if (g >> 16 & 1)
					say_add(s, SAY_GLIDE, ms, hz, hz * 13 / 10, vowel, word);
				else
					say_add(s, SAY_GLIDE, ms, hz * 13 / 10, hz, vowel, word);
			} else if (txt[i] == 's' && i + 1 < end && txt[i + 1] == 'h') {
				say_add(s, SAY_NOISE, 20 + g % 21, 3000, 6000, 0xff, word);
				i += 2;
			} else {
				char c = txt[i++];

				if (strchr("szcxj", c))
					say_add(s, SAY_NOISE, 20 + g % 21, 3000, 6000, 0xff, word);
				else if (strchr("tkpbdgq", c))
					say_add(s, SAY_NOISE, 8, 200, 2000, 0xff, word);
				else
					say_add(s, SAY_HUM, 30, 150 + g % 150, 0, 0xff, word);
			}
		}
		word = (word + 1) & 15;
	}
	while (s->n && s->seg[s->n - 1].kind == SAY_REST)
		s->n--;
}

/* Caller holds s->lock. The LED follows the segment that starts. */
static void say_light(struct aiy_say *s, const struct say_seg *g)
{
	int mode = READ_ONCE(midi_led);
	u32 rgb = 0;

	if (mode && (g->kind == SAY_NOISE || g->kind == SAY_HUM)) {
		rgb = aiy_scale(0xffffff, 128);
	} else if (mode && g->kind != SAY_REST) {
		u32 hue = mode == MIDI_LED_NOTE ? g->vowel * HUE_STEPS / 6 : g->word * HUE_STEPS / 16;

		rgb = aiy_hue_rgb(hue);
	}
	if (rgb != s->led) {
		s->led = rgb;
		schedule_work(&s->led_work);
	}
}

static void say_led(struct work_struct *work)
{
	struct aiy_say *s = container_of(work, struct aiy_say, led_work);
	struct aiy_patterns *p = s->p;
	unsigned long flags;
	u32 rgb;

	spin_lock_irqsave(&s->lock, flags);
	rgb = s->led;
	spin_unlock_irqrestore(&s->lock, flags);

	guard(mutex)(&p->lock);
	if (p->pattern == PAT_OFF && !p->stopped)
		aiy_show(p, rgb);
}

/* Caller holds s->lock. Silences the buzzer and hands it back. */
static void say_finish(struct aiy_say *s)
{
	s->active = false;
	aiy_send_tone(0, false, true);
	aiy_set_speaking(false);
	s->led = 0;
	schedule_work(&s->led_work);
}

static enum hrtimer_restart say_step(struct hrtimer *t)
{
	struct aiy_say *s = container_of(t, struct aiy_say, timer);
	const struct say_seg *g;
	u32 dur, step;
	unsigned long flags;
	int hz = 0;
	bool drum = false;

	spin_lock_irqsave(&s->lock, flags);
	if (!s->active) {
		spin_unlock_irqrestore(&s->lock, flags);
		return HRTIMER_NORESTART;
	}
	g = &s->seg[s->i];
	dur = g->ms * 1000;
	if (!s->t_us)
		say_light(s, g);
	switch (g->kind) {
	case SAY_GLIDE:
		hz = g->hz0 + ((int)g->hz1 - (int)g->hz0) * (int)s->t_us / (int)dur;
		step = SAY_GLIDE_US;
		break;
	case SAY_TRILL:
		hz = s->t_us / SAY_TRILL_US & 1 ? g->hz1 : g->hz0;
		step = SAY_TRILL_US;
		break;
	case SAY_NOISE:
		hz = aiy_noise_hz(&s->lfsr, g->hz0, g->hz1);
		drum = true;
		step = SAY_NOISE_US;
		break;
	case SAY_HUM:
		hz = g->hz0;
		drum = true;
		step = dur;
		break;
	default:
		step = dur;
	}
	aiy_send_tone(hz, drum, true);
	step = min(step, dur - s->t_us);
	s->t_us += step;
	if (s->t_us >= dur) {
		s->t_us = 0;
		if (++s->i >= s->n) {
			say_finish(s);
			spin_unlock_irqrestore(&s->lock, flags);
			return HRTIMER_NORESTART;
		}
	}
	spin_unlock_irqrestore(&s->lock, flags);
	hrtimer_forward_now(t, ns_to_ktime((u64)step * 1000));
	return HRTIMER_RESTART;
}

/* A text without sound stops the speech. A new text replaces the one that plays. */
static ssize_t say_store(struct device *dev, struct device_attribute *attr,
			 const char *buf, size_t count)
{
	struct aiy_say *s = ((struct aiy_patterns *)dev_get_drvdata(dev))->say;
	size_t len = count;
	unsigned long flags;

	if (len && buf[len - 1] == '\n')
		len--;
	if (len > SAY_MAX_TEXT)
		return -EINVAL;

	guard(mutex)(&s->write_lock);
	hrtimer_cancel(&s->timer);
	memcpy(s->text, buf, len);
	s->text_len = len;
	say_parse(s, buf, len);
	spin_lock_irqsave(&s->lock, flags);
	if (!s->n) {
		if (s->active)
			say_finish(s);
	} else {
		aiy_set_speaking(true);
		s->active = true;
		s->i = 0;
		s->t_us = 0;
		s->lfsr = 0xace1;
		hrtimer_start(&s->timer, ns_to_ktime(1000), HRTIMER_MODE_REL);
	}
	spin_unlock_irqrestore(&s->lock, flags);
	return count;
}

/* The last text that was written. */
static ssize_t say_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct aiy_say *s = ((struct aiy_patterns *)dev_get_drvdata(dev))->say;

	guard(mutex)(&s->write_lock);
	return sysfs_emit(buf, "%.*s\n", (int)s->text_len, s->text);
}

static void aiy_say_stop(struct aiy_say *s)
{
	unsigned long flags;

	mutex_lock(&s->write_lock);
	hrtimer_cancel(&s->timer);
	spin_lock_irqsave(&s->lock, flags);
	if (s->active)
		say_finish(s);
	spin_unlock_irqrestore(&s->lock, flags);
	mutex_unlock(&s->write_lock);
	cancel_work_sync(&s->led_work);
}

static DEVICE_ATTR_RW(pattern);
static DEVICE_ATTR(say, 0640, say_show, say_store);
static DEVICE_ATTR_RW(stage);
static DEVICE_ATTR_RO(frame);
static DEVICE_ATTR_RO(patterns);
static DEVICE_ATTR_RW(pattern_color);
static DEVICE_ATTR_RW(pattern_color2);
static DEVICE_ATTR_RW(pattern_brightness);
static DEVICE_ATTR_RW(pattern_value);
static DEVICE_ATTR_RW(pattern_period_ms);
static DEVICE_ATTR_RW(sound);
static DEVICE_ATTR_RO(sounds);
static DEVICE_ATTR_RW(sound_period_ms);
static DEVICE_ATTR_RW(front_pattern);
static DEVICE_ATTR_RW(front_brightness);
static DEVICE_ATTR_RW(front_value);
static DEVICE_ATTR_RW(front_period_ms);

static struct attribute *aiy_attrs[] = {
	&dev_attr_pattern.attr,
	&dev_attr_stage.attr,
	&dev_attr_say.attr,
	&dev_attr_frame.attr,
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

/* Added in probe only when the front LED exists. */
static struct attribute *aiy_front_attrs[] = {
	&dev_attr_front_pattern.attr,
	&dev_attr_front_brightness.attr,
	&dev_attr_front_value.attr,
	&dev_attr_front_period_ms.attr,
	NULL
};

static const struct attribute_group aiy_front_group = {
	.attrs = aiy_front_attrs,
};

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

static void aiy_stop_front(struct aiy_patterns *f)
{
	scoped_guard(mutex, &f->lock)
		f->pattern = PAT_OFF;
	cancel_delayed_work_sync(&f->pattern_work);
	guard(mutex)(&f->lock);
	f->last[0] = -1;
	aiy_show(f, 0);
}

static void aiy_stop(void *data)
{
	struct aiy_patterns *p = data;

	scoped_guard(mutex, &p->lock) {
		p->stopped = true;
		p->pattern = PAT_OFF;
		p->sound = SND_OFF;
	}
	aiy_say_stop(p->say);
	cancel_delayed_work_sync(&p->stage_work);
	cancel_delayed_work_sync(&p->pattern_work);
	cancel_delayed_work_sync(&p->sound_work);
	if (p->front)
		aiy_stop_front(p->front);
	guard(mutex)(&p->lock);
	for (int c = 0; c < 3; c++)
		p->last[c] = -1;
	aiy_show(p, 0);
	aiy_send_tone(0, false, false);
	p->tone = 0;
}

/*
 * MIDI synth on the buzzer: an ALSA card with one rawmidi output port. The
 * buzzer plays one note at a time; midi_mode picks it from the held notes.
 * Tone changes reach GPIO22 about 2 ms after the event, so arpeggio steps
 * shorter than 10 ms do not sound as separate notes.
 */
#define MIDI_MAX_NOTES	16
#define MIDI_DRUMS	9	/* channel 10 */
#define MIDI_MIN_HZ	100	/* notes below and above fold by octaves into the buzzer range */
#define MIDI_MAX_HZ	6000

static bool midi;
module_param(midi, bool, 0444);
MODULE_PARM_DESC(midi, "Register the MIDI synth card AIY Buzzer");
static int midi_index = -2;	/* any free slot except 0, so the card is never the default */
module_param(midi_index, int, 0444);
MODULE_PARM_DESC(midi_index, "ALSA card index of the MIDI synth");
static uint midi_channel;
module_param(midi_channel, uint, 0644);
MODULE_PARM_DESC(midi_channel, "Play only this MIDI channel, 1-16; 0 plays all channels but 10 (drums)");
static uint midi_arpeggio_ms = 30;
module_param(midi_arpeggio_ms, uint, 0644);
MODULE_PARM_DESC(midi_arpeggio_ms, "Step of the arpeggio mode, ms (10-200)");

enum { MIDI_MODE_HIGHEST, MIDI_MODE_LAST, MIDI_MODE_ARPEGGIO };
static const char * const midi_note_modes[] = { "highest", "last", "arpeggio" };
static uint midi_mode;

static int midi_mode_set(const char *val, const struct kernel_param *kp)
{
	for (int i = 0; i < ARRAY_SIZE(midi_note_modes); i++) {
		if (sysfs_streq(val, midi_note_modes[i])) {
			WRITE_ONCE(midi_mode, i);
			return 0;
		}
	}
	return -EINVAL;
}

static int midi_mode_get(char *buf, const struct kernel_param *kp)
{
	return sysfs_emit(buf, "%s\n", midi_note_modes[READ_ONCE(midi_mode)]);
}

static const struct kernel_param_ops midi_mode_ops = {
	.set = midi_mode_set,
	.get = midi_mode_get,
};
module_param_cb(midi_mode, &midi_mode_ops, NULL, 0644);
MODULE_PARM_DESC(midi_mode, "Note that sounds when notes overlap: highest, last or arpeggio");

static int midi_led_set(const char *val, const struct kernel_param *kp)
{
	bool on;
	int i;

	for (i = 0; i < ARRAY_SIZE(midi_led_modes); i++) {
		if (sysfs_streq(val, midi_led_modes[i])) {
			WRITE_ONCE(midi_led, i);
			return 0;
		}
	}
	/* The values of the former boolean option: 0, 1, n, y. */
	i = kstrtobool(val, &on);
	if (!i)
		WRITE_ONCE(midi_led, on ? MIDI_LED_NOTE : MIDI_LED_OFF);
	return i;
}

static int midi_led_get(char *buf, const struct kernel_param *kp)
{
	return sysfs_emit(buf, "%s\n", midi_led_modes[READ_ONCE(midi_led)]);
}

static const struct kernel_param_ops midi_led_ops = {
	.set = midi_led_set,
	.get = midi_led_get,
};
module_param_cb(midi_led, &midi_led_ops, NULL, 0644);
MODULE_PARM_DESC(midi_led, "Light the LED with the MIDI notes while no pattern runs: off, note (hue of the pitch class) or channel (hue of the MIDI channel)");

#define DRUM_STEP_US	700	/* time between two pitch changes of a drum hit */

struct aiy_midi {
	struct aiy_patterns *p;
	struct work_struct led_work;	/* the LED needs p->lock, a mutex */
	u32 led;		/* 0xRRGGBB the LED shows, 0 for off; guarded by lock */
	spinlock_t lock;
	u8 note[MIDI_MAX_NOTES];	/* held notes, oldest first */
	u8 note_ch[MIDI_MAX_NOTES];
	u8 vel[MIDI_MAX_NOTES];
	int count;
	int bend[16];		/* -8192..8191 per channel */
	int arp_step;
	int tone;		/* Hz on the buzzer, 0 for silence */
	u8 status;		/* running status */
	u8 data[2];
	int ndata;
	bool sysex;
	struct hrtimer arp_timer;
	struct hrtimer drum_timer;
	int drum_step;		/* steps played of the running hit */
	int drum_steps;		/* length of the hit, 0 when none runs */
	int drum_hz0, drum_hz1;	/* a pitch drop goes from hz0 to hz1; noise picks in hz0..hz1 */
	bool drum_noise;
	u8 drum_vel;
	u16 lfsr;
};

/* 2^(k/12) for k = 0..12, in parts per million */
static const u32 semitone_ppm[13] = {
	1000000, 1059463, 1122462, 1189207, 1259921, 1334840, 1414214,
	1498307, 1587401, 1681793, 1781797, 1887749, 2000000,
};

/* Equal temperament, A4 (note 69) = 440 Hz; bend 8192 = +2 semitones. */
static int aiy_midi_hz(int note, int bend)
{
	int cents = (note - 69) * 100 + bend * 200 / 8192;
	int oct = cents >= 0 ? cents / 1200 : -((-cents + 1199) / 1200);
	int rem = cents - oct * 1200;
	int s = rem / 100, f = rem % 100;
	u64 ppm = semitone_ppm[s] + (u64)(semitone_ppm[s + 1] - semitone_ppm[s]) * f / 100;
	u64 mhz = div_u64(440000ULL * ppm, 1000000);	/* milli-Hz */
	int hz;

	mhz = oct >= 0 ? mhz << oct : mhz >> -oct;
	hz = DIV_ROUND_CLOSEST_ULL(mhz, 1000);
	while (hz && hz < MIDI_MIN_HZ)
		hz *= 2;
	while (hz > MIDI_MAX_HZ)
		hz /= 2;
	return hz;
}

static bool aiy_midi_arpeggio(void)
{
	return READ_ONCE(midi_mode) == MIDI_MODE_ARPEGGIO;
}

/* Caller holds m->lock. */
static int aiy_midi_pick(struct aiy_midi *m)
{
	int best = m->count - 1;

	if (READ_ONCE(midi_mode) == MIDI_MODE_HIGHEST) {
		for (int i = 0; i < m->count; i++)
			if (m->note[i] > m->note[best])
				best = i;
	} else if (aiy_midi_arpeggio()) {
		best = m->arp_step % m->count;
	}
	return best;
}

/* Caller holds m->lock. The hue is the pitch class or the channel, the level is the velocity. */
static void aiy_midi_light(struct aiy_midi *m)
{
	int mode = READ_ONCE(midi_led);
	u32 rgb = 0;

	if (mode && m->drum_steps) {
		rgb = aiy_scale(0xffffff, m->drum_vel * 2);
	} else if (mode && m->count) {
		int i = aiy_midi_pick(m);
		u32 hue = mode == MIDI_LED_NOTE ? m->note[i] % 12 * HUE_STEPS / 12 :
					     m->note_ch[i] * HUE_STEPS / 16;

		rgb = aiy_scale(aiy_hue_rgb(hue), m->vel[i] * 2);
	}
	if (rgb != m->led) {
		m->led = rgb;
		schedule_work(&m->led_work);
	}
}

/*
 * A running pattern or stage keeps the LED. A write to an LED file ends the
 * light until the next note, like it ends a pattern.
 */
static void aiy_midi_led(struct work_struct *work)
{
	struct aiy_midi *m = container_of(work, struct aiy_midi, led_work);
	struct aiy_patterns *p = m->p;
	unsigned long flags;
	u32 rgb;

	spin_lock_irqsave(&m->lock, flags);
	rgb = m->led;
	spin_unlock_irqrestore(&m->lock, flags);

	guard(mutex)(&p->lock);
	if (p->pattern == PAT_OFF && !p->stopped)
		aiy_show(p, rgb);
}

/* Caller holds m->lock. */
static void aiy_midi_update(struct aiy_midi *m)
{
	int hz = 0, i;

	if (m->count) {
		i = aiy_midi_pick(m);
		hz = aiy_midi_hz(m->note[i], m->bend[m->note_ch[i]]);
	}
	if (!m->drum_steps && hz != m->tone && !aiy_send_tone(hz, false, false))
		m->tone = hz;
	aiy_midi_light(m);
	if (aiy_midi_arpeggio() && m->count > 1 && !hrtimer_active(&m->arp_timer))
		hrtimer_start(&m->arp_timer,
			      ms_to_ktime(clamp(READ_ONCE(midi_arpeggio_ms), 10U, 200U)),
			      HRTIMER_MODE_REL);
}

static enum hrtimer_restart aiy_midi_arp_step(struct hrtimer *t)
{
	struct aiy_midi *m = container_of(t, struct aiy_midi, arp_timer);
	unsigned long flags;
	bool more;

	spin_lock_irqsave(&m->lock, flags);
	m->arp_step++;
	more = aiy_midi_arpeggio() && m->count > 1;
	if (m->count) {
		int i = aiy_midi_pick(m);
		int hz = aiy_midi_hz(m->note[i], m->bend[m->note_ch[i]]);

		if (!m->drum_steps && hz != m->tone && !aiy_send_tone(hz, false, false))
			m->tone = hz;
	}
	aiy_midi_light(m);
	spin_unlock_irqrestore(&m->lock, flags);
	if (!more)
		return HRTIMER_NORESTART;
	hrtimer_forward_now(t, ms_to_ktime(clamp(READ_ONCE(midi_arpeggio_ms), 10U, 200U)));
	return HRTIMER_RESTART;
}

/*
 * A drum hit takes over the buzzer, then the melody note resumes. Kicks and
 * toms drop in pitch; snares and cymbals step through random pitches of a
 * 16-bit LFSR, which sounds like noise.
 */
static void aiy_midi_drum_start(struct aiy_midi *m, int note, int vel)
{
	int ms = 8, hz0 = 200, hz1 = 2000;
	bool noise = true;

	switch (note) {
	case 35: case 36:
		ms = 50; hz0 = 160; hz1 = 50; noise = false; break;
	case 41: case 43: case 45: case 47: case 48: case 50:
		ms = 50; hz0 = 100 + (note - 41) * 15; hz1 = 50; noise = false; break;
	case 38: case 40:
		ms = 70; break;
	case 42: case 44:
		ms = 15; hz0 = 3000; hz1 = 6000; break;
	case 46:
		ms = 60; hz0 = 3000; hz1 = 6000; break;
	case 49: case 51: case 52: case 53: case 55: case 57: case 59:
		ms = 150; hz0 = 2000; hz1 = 6000; break;
	}
	m->drum_steps = ms * 1000 / DRUM_STEP_US;
	m->drum_step = 0;
	m->drum_hz0 = hz0;
	m->drum_hz1 = hz1;
	m->drum_noise = noise;
	m->drum_vel = vel;
	if (!hrtimer_active(&m->drum_timer))
		hrtimer_start(&m->drum_timer, ns_to_ktime(DRUM_STEP_US * 1000), HRTIMER_MODE_REL);
}

/* Caller holds m->lock. Sends the pitch of the current step. */
static void aiy_midi_drum_tone(struct aiy_midi *m)
{
	int hz;

	if (m->drum_noise) {
		hz = aiy_noise_hz(&m->lfsr, m->drum_hz0, m->drum_hz1);
	} else {
		hz = m->drum_hz0 + (m->drum_hz1 - m->drum_hz0) * m->drum_step / m->drum_steps;
	}
	if (!aiy_send_tone(hz, true, false))
		m->tone = hz;
}

static enum hrtimer_restart aiy_midi_drum_step(struct hrtimer *t)
{
	struct aiy_midi *m = container_of(t, struct aiy_midi, drum_timer);
	unsigned long flags;
	bool more;

	spin_lock_irqsave(&m->lock, flags);
	more = m->drum_steps && ++m->drum_step < m->drum_steps;
	if (more) {
		aiy_midi_drum_tone(m);
	} else {
		m->drum_steps = 0;
		aiy_midi_update(m);
	}
	spin_unlock_irqrestore(&m->lock, flags);
	if (!more)
		return HRTIMER_NORESTART;
	hrtimer_forward_now(t, ns_to_ktime(DRUM_STEP_US * 1000));
	return HRTIMER_RESTART;
}

/* Caller holds m->lock. */
static void aiy_midi_note_off(struct aiy_midi *m, int ch, int note)
{
	for (int i = 0; i < m->count; i++) {
		if (m->note[i] != note || m->note_ch[i] != ch)
			continue;
		memmove(&m->note[i], &m->note[i + 1], m->count - i - 1);
		memmove(&m->note_ch[i], &m->note_ch[i + 1], m->count - i - 1);
		memmove(&m->vel[i], &m->vel[i + 1], m->count - i - 1);
		m->count--;
		return;
	}
}

/* Caller holds m->lock. */
static void aiy_midi_reset(struct aiy_midi *m)
{
	m->count = 0;
	m->drum_steps = 0;
	memset(m->bend, 0, sizeof(m->bend));
	m->status = 0;
	m->ndata = 0;
	m->sysex = false;
}

/* Caller holds m->lock. */
static void aiy_midi_message(struct aiy_midi *m)
{
	int ch = m->status & 0x0f, a = m->data[0], b = m->data[1];
	uint chan;

	if (READ_ONCE(midi_drums) && ch == MIDI_DRUMS) {
		if ((m->status & 0xf0) == 0x90 && b) {
			aiy_midi_drum_start(m, a, b);
			aiy_midi_drum_tone(m);
		}
		return;
	}
	chan = READ_ONCE(midi_channel);
	if (chan ? ch != chan - 1 : ch == MIDI_DRUMS)
		return;
	switch (m->status & 0xf0) {
	case 0x90:
		aiy_midi_note_off(m, ch, a);
		if (!b)
			break;
		if (m->count == MIDI_MAX_NOTES)
			aiy_midi_note_off(m, m->note_ch[0], m->note[0]);
		m->note[m->count] = a;
		m->note_ch[m->count] = ch;
		m->vel[m->count] = b;
		m->count++;
		break;
	case 0x80:
		aiy_midi_note_off(m, ch, a);
		break;
	case 0xb0:
		if (a == 120 || a == 123)	/* all sound off, all notes off */
			m->count = 0;
		else if (a == 121)		/* reset all controllers */
			m->bend[ch] = 0;
		break;
	case 0xe0:
		m->bend[ch] = (a | b << 7) - 8192;
		break;
	}
}

/* Caller holds m->lock. */
static void aiy_midi_byte(struct aiy_midi *m, u8 c)
{
	if (c >= 0xf8) {		/* real time */
		if (c == 0xff)
			aiy_midi_reset(m);
		return;
	}
	if (c == 0xf0) {
		m->sysex = true;
		return;
	}
	if (c & 0x80) {
		m->sysex = false;
		m->status = c < 0xf0 ? c : 0;	/* system common ends running status */
		m->ndata = 0;
		return;
	}
	if (m->sysex || !m->status)
		return;
	m->data[m->ndata++] = c;
	switch (m->status & 0xf0) {
	case 0xc0:
	case 0xd0:
		m->ndata = 0;		/* one data byte, no effect on the buzzer */
		return;
	}
	if (m->ndata < 2)
		return;
	m->ndata = 0;
	aiy_midi_message(m);
}

static int aiy_midi_open(struct snd_rawmidi_substream *s)
{
	return 0;
}

static int aiy_midi_close(struct snd_rawmidi_substream *s)
{
	struct aiy_midi *m = s->rmidi->card->private_data;
	unsigned long flags;

	spin_lock_irqsave(&m->lock, flags);
	aiy_midi_reset(m);
	aiy_midi_update(m);
	spin_unlock_irqrestore(&m->lock, flags);
	return 0;
}

static void aiy_midi_trigger(struct snd_rawmidi_substream *s, int up)
{
	struct aiy_midi *m = s->rmidi->card->private_data;
	unsigned long flags;
	u8 buf[32];
	int n;

	if (!up)
		return;
	spin_lock_irqsave(&m->lock, flags);
	while ((n = snd_rawmidi_transmit(s, buf, sizeof(buf))) > 0)
		for (int i = 0; i < n; i++)
			aiy_midi_byte(m, buf[i]);
	aiy_midi_update(m);
	spin_unlock_irqrestore(&m->lock, flags);
}

static const struct snd_rawmidi_ops aiy_midi_ops = {
	.open = aiy_midi_open,
	.close = aiy_midi_close,
	.trigger = aiy_midi_trigger,
};

static void aiy_midi_free(struct snd_card *card)
{
	struct aiy_midi *m = card->private_data;

	hrtimer_cancel(&m->arp_timer);
	hrtimer_cancel(&m->drum_timer);
	m->led = 0;
	cancel_work_sync(&m->led_work);
	aiy_midi_led(&m->led_work);
	aiy_send_tone(0, false, false);
}

/* Caller makes sure that aiy_midi_create does not run. */
static void aiy_midi_destroy(struct aiy_patterns *p)
{
	if (p->midi_card)
		snd_card_free(p->midi_card);
	if (p->midi_child)
		platform_device_unregister(p->midi_child);
	p->midi_card = NULL;
	p->midi_child = NULL;
}

static int aiy_vol_info(struct snd_kcontrol *k, struct snd_ctl_elem_info *i)
{
	i->type = SNDRV_CTL_ELEM_TYPE_INTEGER;
	i->count = 1;
	i->value.integer.min = 0;
	i->value.integer.max = 100;
	return 0;
}

static int aiy_vol_get(struct snd_kcontrol *k, struct snd_ctl_elem_value *v)
{
	v->value.integer.value[0] = READ_ONCE(vol[k->private_value]);
	return 0;
}

static int aiy_vol_put(struct snd_kcontrol *k, struct snd_ctl_elem_value *v)
{
	int val = clamp_val(v->value.integer.value[0], 0, 100);
	bool changed = val != vol[k->private_value];

	WRITE_ONCE(vol[k->private_value], val);
	return changed;
}

static int aiy_sw_get(struct snd_kcontrol *k, struct snd_ctl_elem_value *v)
{
	v->value.integer.value[0] = READ_ONCE(melody_on);
	return 0;
}

static int aiy_sw_put(struct snd_kcontrol *k, struct snd_ctl_elem_value *v)
{
	bool val = v->value.integer.value[0];
	bool changed = val != melody_on;

	WRITE_ONCE(melody_on, val);
	return changed;
}

/* The drums switch is the option midi_drums. */
static int aiy_drums_get(struct snd_kcontrol *k, struct snd_ctl_elem_value *v)
{
	v->value.integer.value[0] = READ_ONCE(midi_drums);
	return 0;
}

static int aiy_drums_put(struct snd_kcontrol *k, struct snd_ctl_elem_value *v)
{
	bool val = v->value.integer.value[0];
	bool changed = val != midi_drums;

	WRITE_ONCE(midi_drums, val);
	return changed;
}

/* Arpeggio step in ms, the option midi_arpeggio_ms. */
static int aiy_arp_info(struct snd_kcontrol *k, struct snd_ctl_elem_info *i)
{
	i->type = SNDRV_CTL_ELEM_TYPE_INTEGER;
	i->count = 1;
	i->value.integer.min = 10;
	i->value.integer.max = 200;
	return 0;
}

static int aiy_arp_get(struct snd_kcontrol *k, struct snd_ctl_elem_value *v)
{
	v->value.integer.value[0] = clamp(READ_ONCE(midi_arpeggio_ms), 10U, 200U);
	return 0;
}

static int aiy_arp_put(struct snd_kcontrol *k, struct snd_ctl_elem_value *v)
{
	uint val = clamp_val(v->value.integer.value[0], 10, 200);
	bool changed = val != clamp(midi_arpeggio_ms, 10U, 200U);

	WRITE_ONCE(midi_arpeggio_ms, val);
	return changed;
}

/* Enumerated controls: each one is an option that holds an index. */
static const char * const midi_channel_names[] = {
	"All", "1", "2", "3", "4", "5", "6", "7", "8",
	"9", "10", "11", "12", "13", "14", "15", "16",
};

static const struct aiy_enum {
	const char * const *names;
	unsigned int n;
	uint *var;
} aiy_enums[] = {
	{ midi_led_modes, ARRAY_SIZE(midi_led_modes), &midi_led },
	{ midi_note_modes, ARRAY_SIZE(midi_note_modes), &midi_mode },
	{ midi_channel_names, ARRAY_SIZE(midi_channel_names), &midi_channel },
};

static int aiy_enum_info(struct snd_kcontrol *k, struct snd_ctl_elem_info *i)
{
	const struct aiy_enum *e = &aiy_enums[k->private_value];

	return snd_ctl_enum_info(i, 1, e->n, e->names);
}

static int aiy_enum_get(struct snd_kcontrol *k, struct snd_ctl_elem_value *v)
{
	const struct aiy_enum *e = &aiy_enums[k->private_value];

	v->value.enumerated.item[0] = min(READ_ONCE(*e->var), e->n - 1);
	return 0;
}

static int aiy_enum_put(struct snd_kcontrol *k, struct snd_ctl_elem_value *v)
{
	const struct aiy_enum *e = &aiy_enums[k->private_value];
	uint val = v->value.enumerated.item[0];

	if (val >= e->n)
		return -EINVAL;
	if (val == *e->var)
		return 0;
	WRITE_ONCE(*e->var, val);
	return 1;
}

#define AIY_CTL(_name, _pv, _info, _get, _put) \
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = _name, .private_value = _pv, \
	  .info = _info, .get = _get, .put = _put }

/* Changes apply from the next tone or MIDI message. */
static const struct snd_kcontrol_new aiy_controls[] = {
	AIY_CTL("Melody Playback Volume", 0, aiy_vol_info, aiy_vol_get, aiy_vol_put),
	AIY_CTL("Melody Playback Switch", 0, snd_ctl_boolean_mono_info, aiy_sw_get, aiy_sw_put),
	AIY_CTL("Drums Playback Volume", 1, aiy_vol_info, aiy_vol_get, aiy_vol_put),
	AIY_CTL("Drums Playback Switch", 0, snd_ctl_boolean_mono_info, aiy_drums_get, aiy_drums_put),
	AIY_CTL("MIDI LED Mode", 0, aiy_enum_info, aiy_enum_get, aiy_enum_put),
	AIY_CTL("MIDI Note Mode", 1, aiy_enum_info, aiy_enum_get, aiy_enum_put),
	AIY_CTL("MIDI Channel", 2, aiy_enum_info, aiy_enum_get, aiy_enum_put),
	AIY_CTL("MIDI Arpeggio Step", 0, aiy_arp_info, aiy_arp_get, aiy_arp_put),
};

/*
 * Runs from a work item after probe returns, so that the ALSA registration
 * never runs under the device lock of this device. The card hangs on a child
 * device: on this device its directory "sound" would clash with the
 * attribute "sound".
 */
static void aiy_midi_create(struct work_struct *work)
{
	struct aiy_patterns *p = container_of(work, struct aiy_patterns, midi_work);
	struct snd_rawmidi *rmidi;
	struct snd_card *card;
	struct aiy_midi *m;
	int ret;

	p->midi_child = platform_device_register_data(p->dev, "aiy-buzzer-midi",
						      PLATFORM_DEVID_NONE, NULL, 0);
	if (IS_ERR(p->midi_child)) {
		ret = PTR_ERR(p->midi_child);
		p->midi_child = NULL;
		goto fail;
	}
	ret = snd_card_new(&p->midi_child->dev, midi_index, "AIYBuzzer", THIS_MODULE,
			   sizeof(*m), &card);
	if (ret)
		goto fail;
	p->midi_card = card;
	m = card->private_data;
	m->p = p;
	INIT_WORK(&m->led_work, aiy_midi_led);
	spin_lock_init(&m->lock);
	hrtimer_init(&m->arp_timer, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
	m->arp_timer.function = aiy_midi_arp_step;
	hrtimer_init(&m->drum_timer, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
	m->drum_timer.function = aiy_midi_drum_step;
	m->lfsr = 0xace1;
	card->private_free = aiy_midi_free;
	strscpy(card->driver, "aiy-patterns", sizeof(card->driver));
	strscpy(card->shortname, "AIY Buzzer", sizeof(card->shortname));
	strscpy(card->longname, "AIY Vision Bonnet buzzer MIDI synth", sizeof(card->longname));

	strscpy(card->mixername, "AIY Buzzer", sizeof(card->mixername));
	for (int i = 0; i < ARRAY_SIZE(aiy_controls); i++) {
		ret = snd_ctl_add(card, snd_ctl_new1(&aiy_controls[i], NULL));
		if (ret)
			goto fail;
	}
	ret = snd_rawmidi_new(card, "AIY Buzzer", 0, 1, 0, &rmidi);
	if (ret)
		goto fail;
	strscpy(rmidi->name, "AIY Buzzer", sizeof(rmidi->name));
	rmidi->info_flags = SNDRV_RAWMIDI_INFO_OUTPUT;
	snd_rawmidi_set_ops(rmidi, SNDRV_RAWMIDI_STREAM_OUTPUT, &aiy_midi_ops);
	ret = snd_card_register(card);
	if (ret)
		goto fail;
	dev_info(p->dev, "MIDI port AIY Buzzer on card %d\n", card->number);
	return;
fail:
	/* The LED and the sounds work without the MIDI port. */
	dev_warn(p->dev, "no MIDI port: %d\n", ret);
	aiy_midi_destroy(p);
}

static void aiy_midi_remove(void *data)
{
	struct aiy_patterns *p = data;

	cancel_work_sync(&p->midi_work);
	aiy_midi_destroy(p);
}

/* The front LED is optional: without it the driver runs as a button-LED driver. */
static int aiy_probe_front(struct device *dev, struct aiy_patterns *p)
{
	struct aiy_patterns *f;
	struct led_classdev *led;
	struct module *owner;
	int ret;

	led = aiy_get_led(led_front, &owner);
	if (!led) {
		dev_info(dev, "front LED %s not found, front_* files absent\n", led_front);
		return 0;
	}
	f = devm_kzalloc(dev, sizeof(*f), GFP_KERNEL);
	if (!f) {
		module_put(owner);
		return -ENOMEM;
	}
	mutex_init(&f->lock);
	INIT_DELAYED_WORK(&f->pattern_work, aiy_pattern_frame);
	f->single = true;
	f->rgb[0] = led;
	f->owner[0] = owner;
	f->color = 0xffffff;
	f->brightness = 255;
	f->period_ms = PERIOD_DEFAULT_MS;
	for (int c = 0; c < 3; c++)
		f->last[c] = -1;
	ret = devm_add_action_or_reset(dev, aiy_put_leds, f);
	if (ret)
		return ret;
	ret = devm_device_add_group(dev, &aiy_front_group);
	if (ret)
		return ret;
	p->front = f;
	dev_info(dev, "front LED %s\n", led_front);
	return 0;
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
	p->say = devm_kzalloc(dev, sizeof(*p->say), GFP_KERNEL);
	if (!p->say)
		return -ENOMEM;
	p->say->p = p;
	mutex_init(&p->say->write_lock);
	spin_lock_init(&p->say->lock);
	hrtimer_init(&p->say->timer, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
	p->say->timer.function = say_step;
	INIT_WORK(&p->say->led_work, say_led);
	INIT_DELAYED_WORK(&p->pattern_work, aiy_pattern_frame);
	INIT_DELAYED_WORK(&p->sound_work, aiy_sound_tick);
	INIT_DELAYED_WORK(&p->stage_work, aiy_stage_next);
	INIT_WORK(&p->midi_work, aiy_midi_create);
	p->dev = dev;
	p->stage_shown = -1;
	/* jiffies start 5 min before the wrap, so 0 is not a past time. */
	p->stage_hold_end = jiffies;
	p->color = boot_color & 0xffffff;
	p->brightness = 255;
	p->period_ms = PERIOD_DEFAULT_MS;
	p->sound_period_ms = SOUND_PERIOD_DEFAULT_MS;
	for (int c = 0; c < 3; c++)
		p->last[c] = -1;
	platform_set_drvdata(pdev, p);

	vol[0] = min(volume, 100U);
	vol[1] = min(drum_volume, 100U);
	ret = aiy_buzzer_get(dev);
	if (ret)
		return ret;
	ret = devm_add_action(dev, aiy_put_leds, p);
	if (ret)
		return ret;
	for (int c = 0; c < 3; c++) {
		p->rgb[c] = aiy_get_led(names[c], &p->owner[c]);
		if (!p->rgb[c])
			return dev_err_probe(dev, -EPROBE_DEFER, "LED %s not found\n", names[c]);
	}

	ret = aiy_probe_front(dev, p);
	if (ret)
		return ret;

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
	if (midi) {
		ret = devm_add_action_or_reset(dev, aiy_midi_remove, p);
		if (ret)
			return ret;
		schedule_work(&p->midi_work);
	}
	dev_info(dev, "button LED %s %s %s, buzzer %s\n", names[0], names[1], names[2],
		 aiy_have_beeper() ? "found" : "absent");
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

module_platform_driver(aiy_driver);

MODULE_DESCRIPTION("Light and tone patterns for the Google AIY Vision Bonnet button LED and buzzer");
MODULE_SOFTDEP("pre: leds-ktd202x");
MODULE_LICENSE("Dual MIT/GPL");
