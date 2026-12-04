// SPDX-License-Identifier: GPL-2.0
/*
 * a40-haptic: vibration motor for the Galaxy A40 on mainline Linux.
 *
 * The coin (ERM) motor hangs off the S2MU106 haptic block (I2C 0x3A on the
 * S2MU106 bus, 13840000.i2c). In the stock "ERM_GPIO" mode (DT
 * haptic,operation_mode = <1>) Samsung's s2mu106_haptic driver just switches
 * the motor enable pin gpp0-3 on and off; S-Boot already leaves HAPTIC_MODE
 * (0x09) at 0x41 (ERM_HDPWM). The one register Samsung's init sets that S-Boot
 * does not is AMPCOEF1 (0x19): 0x74 (S-Boot leaves 0x7f, and then the motor
 * does not move).
 *
 * This daemon sets that, and exposes a standard force-feedback input device
 * ("a40-vibrator", FF_RUMBLE/FF_PERIODIC/FF_CONSTANT via uinput) so feedbackd,
 * fftest and anything else using the Linux FF API can drive the motor: an
 * effect turns gpp0-3 on for its length (times its repeat count).
 */
#include <dirent.h>
#include <limits.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/gpio.h>
#include <linux/i2c-dev.h>
#include <linux/uinput.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>

#define HAPTIC_ADDR	0x3a
#define REG_MODE	0x09
#define REG_AMPCOEF1	0x19
#define MODE_ERM_HDPWM	0x41
#define AMPCOEF1_VAL	0x74
#define MAX_EFFECTS	16
#define MAX_PLAY_MS	10000		/* cap for "infinite" (length 0) effects */

struct effect {
	int used;
	int length_ms, delay_ms;
};

static struct effect effects[MAX_EFFECTS];
static int line_fd = -1;
static volatile sig_atomic_t quit;

static long now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000;
}

/* Find the I2C bus whose adapter sits under the given controller address. */
static int find_i2c_bus(const char *ctrl)
{
	char path[PATH_MAX], real[PATH_MAX];
	struct dirent *d;
	DIR *dir = opendir("/sys/bus/i2c/devices");
	int bus = -1;

	if (!dir)
		return -1;
	while ((d = readdir(dir))) {
		if (strncmp(d->d_name, "i2c-", 4))
			continue;
		snprintf(path, sizeof(path), "/sys/bus/i2c/devices/%.64s/..", d->d_name);
		if (realpath(path, real) && strstr(real, ctrl)) {
			bus = atoi(d->d_name + 4);
			break;
		}
	}
	closedir(dir);
	return bus;
}

static int haptic_init(void)
{
	char dev[32];
	unsigned char w[2], r;
	int bus = find_i2c_bus("13840000"), fd, ret = -1;

	if (bus < 0) {
		fprintf(stderr, "a40-haptic: S2MU106 I2C bus not found\n");
		return -1;
	}
	snprintf(dev, sizeof(dev), "/dev/i2c-%d", bus);
	fd = open(dev, O_RDWR);
	if (fd < 0 || ioctl(fd, I2C_SLAVE_FORCE, HAPTIC_ADDR) < 0) {
		perror(dev);
		goto out;
	}
	w[0] = REG_MODE; w[1] = MODE_ERM_HDPWM;
	if (write(fd, w, 2) != 2)
		goto io;
	w[0] = REG_AMPCOEF1; w[1] = AMPCOEF1_VAL;
	if (write(fd, w, 2) != 2)
		goto io;
	w[0] = REG_AMPCOEF1;
	if (write(fd, w, 1) != 1 || read(fd, &r, 1) != 1)
		goto io;
	fprintf(stderr, "a40-haptic: %s 0x%02x: mode 0x%02x, AMPCOEF1 0x%02x\n",
		dev, HAPTIC_ADDR, MODE_ERM_HDPWM, r);
	ret = 0;
	goto out;
io:
	perror("a40-haptic: haptic registers");
out:
	if (fd >= 0)
		close(fd);
	return ret;
}

/* Request gpp0-3 (motor enable) as an output, low. */
static int motor_line_init(void)
{
	char path[64], label[64];
	struct gpio_v2_line_request req;
	int i;

	for (i = 0; i < 64; i++) {
		struct gpiochip_info info;
		int fd;

		snprintf(path, sizeof(path), "/dev/gpiochip%d", i);
		fd = open(path, O_RDWR);
		if (fd < 0)
			continue;
		if (ioctl(fd, GPIO_GET_CHIPINFO_IOCTL, &info) == 0 &&
		    !strcmp(info.label, "gpp0")) {
			memset(&req, 0, sizeof(req));
			req.offsets[0] = 3;
			req.num_lines = 1;
			req.config.flags = GPIO_V2_LINE_FLAG_OUTPUT;
			strcpy(req.consumer, "a40-haptic");
			if (ioctl(fd, GPIO_V2_GET_LINE_IOCTL, &req) < 0) {
				perror("a40-haptic: request gpp0-3");
				close(fd);
				return -1;
			}
			close(fd);
			line_fd = req.fd;
			strcpy(label, info.label);
			fprintf(stderr, "a40-haptic: motor enable %s line 3 (%s)\n", label, path);
			return 0;
		}
		close(fd);
	}
	fprintf(stderr, "a40-haptic: gpio bank gpp0 not found\n");
	return -1;
}

static void motor(int on)
{
	struct gpio_v2_line_values v = { .bits = on ? 1 : 0, .mask = 1 };

	if (ioctl(line_fd, GPIO_V2_LINE_SET_VALUES_IOCTL, &v) < 0)
		perror("a40-haptic: set gpp0-3");
}

static int uinput_init(void)
{
	struct uinput_setup us;
	int fd = open("/dev/uinput", O_RDWR | O_NONBLOCK);

	if (fd < 0) {
		perror("/dev/uinput");
		return -1;
	}
	ioctl(fd, UI_SET_EVBIT, EV_FF);
	ioctl(fd, UI_SET_FFBIT, FF_RUMBLE);
	ioctl(fd, UI_SET_FFBIT, FF_PERIODIC);
	ioctl(fd, UI_SET_FFBIT, FF_SINE);
	ioctl(fd, UI_SET_FFBIT, FF_SQUARE);
	ioctl(fd, UI_SET_FFBIT, FF_CONSTANT);
	ioctl(fd, UI_SET_FFBIT, FF_GAIN);
	memset(&us, 0, sizeof(us));
	us.id.bustype = BUS_HOST;
	us.id.vendor = 0x04e8;		/* Samsung */
	us.id.product = 0xa405;
	strcpy(us.name, "a40-vibrator");
	us.ff_effects_max = MAX_EFFECTS;
	if (ioctl(fd, UI_DEV_SETUP, &us) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) {
		perror("a40-haptic: uinput setup");
		close(fd);
		return -1;
	}
	return fd;
}

static void on_signal(int s)
{
	(void)s;
	quit = 1;
}

int main(void)
{
	long stop_at = 0, start_at = 0;
	int ufd, gain = 0xffff;

	if (haptic_init() < 0 || motor_line_init() < 0)
		return 1;
	motor(0);
	ufd = uinput_init();
	if (ufd < 0)
		return 1;
	signal(SIGTERM, on_signal);
	signal(SIGINT, on_signal);
	fprintf(stderr, "a40-haptic: force-feedback device \"a40-vibrator\" ready\n");

	while (!quit) {
		struct pollfd p = { .fd = ufd, .events = POLLIN };
		long t = now_ms(), timeout = -1;
		struct input_event ev;

		/* pending start (effect delay) and stop times */
		if (start_at && t >= start_at) {
			motor(gain > 0);
			start_at = 0;
		}
		if (stop_at && !start_at && t >= stop_at) {
			motor(0);
			stop_at = 0;
		}
		if (start_at)
			timeout = start_at - t;
		else if (stop_at)
			timeout = stop_at - t;
		if (poll(&p, 1, timeout < 0 ? -1 : (int)timeout) <= 0)
			continue;
		while (read(ufd, &ev, sizeof(ev)) == sizeof(ev)) {
			if (ev.type == EV_UINPUT && ev.code == UI_FF_UPLOAD) {
				struct uinput_ff_upload up = { .request_id = ev.value };

				if (ioctl(ufd, UI_BEGIN_FF_UPLOAD, &up) < 0)
					continue;
				if (up.effect.id >= 0 && up.effect.id < MAX_EFFECTS) {
					effects[up.effect.id].used = 1;
					effects[up.effect.id].length_ms = up.effect.replay.length;
					effects[up.effect.id].delay_ms = up.effect.replay.delay;
					up.retval = 0;
				} else {
					up.retval = -EINVAL;
				}
				ioctl(ufd, UI_END_FF_UPLOAD, &up);
			} else if (ev.type == EV_UINPUT && ev.code == UI_FF_ERASE) {
				struct uinput_ff_erase er = { .request_id = ev.value };

				if (ioctl(ufd, UI_BEGIN_FF_ERASE, &er) < 0)
					continue;
				if (er.effect_id < MAX_EFFECTS)
					effects[er.effect_id].used = 0;
				er.retval = 0;
				ioctl(ufd, UI_END_FF_ERASE, &er);
			} else if (ev.type == EV_FF && ev.code == FF_GAIN) {
				gain = ev.value;
			} else if (ev.type == EV_FF && ev.code < MAX_EFFECTS) {
				struct effect *e = &effects[ev.code];
				long len;

				if (!e->used)
					continue;
				if (ev.value <= 0) {	/* stop */
					motor(0);
					start_at = stop_at = 0;
					continue;
				}
				len = e->length_ms ? (long)e->length_ms * ev.value : MAX_PLAY_MS;
				if (len > MAX_PLAY_MS)
					len = MAX_PLAY_MS;
				start_at = now_ms() + e->delay_ms;
				stop_at = start_at + len;
				if (!e->delay_ms) {
					motor(gain > 0);
					start_at = 0;
				}
			}
		}
	}
	motor(0);
	ioctl(ufd, UI_DEV_DESTROY);
	return 0;
}
