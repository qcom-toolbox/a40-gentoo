// SPDX-License-Identifier: GPL-2.0
/*
 * a40-charger: S2MU106 charger control for the Galaxy A40 on mainline Linux.
 * Replaces a40-chgwdt (it keeps feeding the charger watchdog the same way).
 *
 * S-Boot leaves the charger at 500 mA input / 450 mA fast charge, 4.35 V
 * float. Samsung's driver raises the limits per cable type (stock DT
 * cable-info: USB 500/500, CDP 1500/1500, TA 1800/2100) and backs the input
 * current off in 25 mA steps while the charger's input voltage regulation
 * (IVR, CHG_STATUS5 bit 3) says the source is sagging.
 *
 * Here:
 *   - no input (CHG_STATUS0 CHGIN not 3/5): nothing to do
 *   - a USB host has enumerated our gadget (/sys/class/udc/x/state =
 *     "configured"): computer port, 900 mA input / 1000 mA charge
 *   - otherwise, after SETTLE_S seconds of input: wall charger, 1800 mA input
 *     (Samsung's TA default) / 1500 mA charge (below Samsung's 2100 mA: there
 *     is no battery temperature reading for its swelling limits yet)
 *   - IVR active twice in a row: input limit -25 mA, down to 300 mA
 *   - watchdog: as s2mu106_wdt_clear() (see a40-chgwdt)
 *   - input present -> /sys/module/a40_s2mu106_fg/parameters/online, which
 *     drives the fuel gauge module's "usb" power supply (Plasma: plugged in)
 * The float voltage is left at S-Boot's 4.35 V (stock chg_float_voltage).
 */
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/i2c-dev.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define CHG_ADDR	0x3d
#define CHG_STATUS0	0x0e	/* bits 2:0 CHGIN: 3 or 5 = valid input */
#define CHG_STATUS1	0x0f	/* bits 7:4 fault: 1 WD_SUSPEND, 2 WD_RST */
#define CHG_STATUS5	0x13	/* bit 3 IVR active */
#define CHG_CTRL0	0x18	/* bits 3:0 mode: 1 buck, 3 charge */
#define CHG_CTRL1	0x19	/* bits 6:0 input current limit: (mA - 50) / 25 */
#define CHG_CTRL7	0x1f	/* bits 5:0 fast charge current: mA / 50 - 1 */
#define CHG_CTRL12	0x24	/* bit 0 WDT_CLR */

#define SETTLE_S	5
#define PC_INPUT	900
#define PC_CHARGE	1000
#define TA_INPUT	1800
#define TA_CHARGE	1500
#define MIN_INPUT	300
#define STEP		25

static int fd;
static volatile sig_atomic_t quit;

static void __attribute__((format(printf, 1, 2))) logf_(const char *fmt, ...)
{
	char t[16];
	time_t now = time(NULL);
	va_list ap;

	strftime(t, sizeof(t), "%H:%M:%S", localtime(&now));
	printf("%s ", t);
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
	fflush(stdout);
}

static int rd(unsigned char reg)
{
	unsigned char v;

	if (write(fd, &reg, 1) != 1 || read(fd, &v, 1) != 1)
		return -1;
	return v;
}

static int wr(unsigned char reg, unsigned char v)
{
	unsigned char b[2] = { reg, v };

	return write(fd, b, 2) == 2 ? 0 : -1;
}

static int upd(unsigned char reg, unsigned char mask, unsigned char v)
{
	int old = rd(reg);

	if (old < 0)
		return -1;
	return wr(reg, (old & ~mask) | (v & mask));
}

static int input_ma(void)
{
	int v = rd(CHG_CTRL1);

	return v < 0 ? -1 : (v & 0x7f) * 25 + 50;
}

static void set_input(int ma)
{
	int code = ma <= 100 ? 0x02 : (ma - 50) / 25;

	upd(CHG_CTRL1, 0x7f, code);
}

static void set_charge(int ma)
{
	int code = ma <= 100 ? 0x01 : ma / 50 - 1;

	upd(CHG_CTRL7, 0x3f, code);
}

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

/* Has a USB host enumerated one of our gadgets? */
static int usb_host_attached(void)
{
	char path[PATH_MAX], state[32] = "";
	struct dirent *d;
	DIR *dir = opendir("/sys/class/udc");
	int host = 0;

	if (!dir)
		return 0;
	while ((d = readdir(dir))) {
		FILE *f;

		if (d->d_name[0] == '.')
			continue;
		snprintf(path, sizeof(path), "/sys/class/udc/%.64s/state", d->d_name);
		f = fopen(path, "r");
		if (f) {
			if (fgets(state, sizeof(state), f) && !strncmp(state, "configured", 10))
				host = 1;
			fclose(f);
		}
	}
	closedir(dir);
	return host;
}

/* Tell the fuel gauge module (a40_s2mu106_fg "usb" power supply) whether
 * input is present, so UPower/Plasma show the phone as plugged in. */
#define ONLINE_PARAM "/sys/module/a40_s2mu106_fg/parameters/online"
static void report_online(int present)
{
	char cur[16] = "";
	FILE *f = fopen(ONLINE_PARAM, "r");

	if (!f)
		return;			/* module not loaded (yet) */
	if (!fgets(cur, sizeof(cur), f))
		cur[0] = 0;
	fclose(f);
	if (atoi(cur) == present && cur[0] != '-')
		return;
	f = fopen(ONLINE_PARAM, "w");
	if (f) {
		fprintf(f, "%d\n", present);
		fclose(f);
	}
}

static void wdt_kick(void)
{
	int st1, ctrl0;

	upd(CHG_CTRL12, 0x01, 0x01);
	st1 = rd(CHG_STATUS1);
	ctrl0 = rd(CHG_CTRL0);
	if (st1 >= 0 && ctrl0 >= 0 && ((st1 >> 4) == 1 || (st1 >> 4) == 2) && (ctrl0 & 0x0f) == 3) {
		logf_("watchdog fault (%#x): restarting charge", st1);
		upd(CHG_CTRL0, 0x0f, 1);
		usleep(100000);
		upd(CHG_CTRL0, 0x0f, 3);
	}
}

static void on_signal(int s)
{
	(void)s;
	quit = 1;
}

int main(void)
{
	char dev[32];
	int bus = find_i2c_bus("13840000"), present_s = 0, ivr_count = 0;
	enum { NONE, PC, TA } kind = NONE, last = NONE;
	long tick = 0;

	if (bus < 0) {
		fprintf(stderr, "a40-charger: S2MU106 I2C bus not found\n");
		return 1;
	}
	snprintf(dev, sizeof(dev), "/dev/i2c-%d", bus);
	fd = open(dev, O_RDWR);
	if (fd < 0 || ioctl(fd, I2C_SLAVE_FORCE, CHG_ADDR) < 0) {
		perror(dev);
		return 1;
	}
	signal(SIGTERM, on_signal);
	signal(SIGINT, on_signal);
	logf_("a40-charger on %s 0x%02x: input %d mA, charge %d mA", dev, CHG_ADDR,
	      input_ma(), ((rd(CHG_CTRL7) & 0x3f) + 1) * 50);

	while (!quit) {
		int s0 = rd(CHG_STATUS0), chgin = s0 < 0 ? 0 : s0 & 0x07;
		int present = chgin == 3 || chgin == 5;

		if (tick % 15 == 0)		/* every 30 s, like a40-chgwdt */
			wdt_kick();
		report_online(present);

		if (!present) {
			present_s = 0;
			kind = NONE;
		} else {
			present_s += 2;
			if (usb_host_attached())
				kind = PC;
			else if (present_s >= SETTLE_S)
				kind = TA;
		}
		if (kind != last) {
			if (kind == PC) {
				set_input(PC_INPUT);
				set_charge(PC_CHARGE);
				logf_("computer USB port: input %d mA, charge %d mA", PC_INPUT, PC_CHARGE);
			} else if (kind == TA) {
				set_input(TA_INPUT);
				set_charge(TA_CHARGE);
				logf_("charger: input %d mA, charge %d mA", TA_INPUT, TA_CHARGE);
			} else {
				logf_("no input");
			}
			last = kind;
			ivr_count = 0;
		}
		/* source sagging: back the input current off like reduce_input_current() */
		if (kind != NONE) {
			int s5 = rd(CHG_STATUS5);

			if (s5 >= 0 && (s5 & 0x08)) {
				if (++ivr_count >= 2) {
					int cur = input_ma();

					if (cur > MIN_INPUT) {
						set_input(cur - STEP > MIN_INPUT ? cur - STEP : MIN_INPUT);
						logf_("input voltage sagging (IVR): input %d -> %d mA", cur, input_ma());
					}
					ivr_count = 0;
				}
			} else {
				ivr_count = 0;
			}
		}
		tick++;
		sleep(2);
	}
	return 0;
}
