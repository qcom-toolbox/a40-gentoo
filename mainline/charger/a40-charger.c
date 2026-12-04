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
 *     / 2100 mA charge (Samsung's TA defaults)
 *   - battery temperature (thermistor on ADC channel 1, read through /dev/mem
 *     like Samsung's exynos_adc_v3 + sec_battery temp table) caps the charge
 *     current with Samsung's swelling/overheat limits (stock DT, 0.1 C):
 *       >= 50.0 stop charging (resume below 48.0)
 *       >= 41.0 1050 mA       (until below 39.0)
 *       <  15.0  700 mA       (until above 17.0)
 *       <   5.0  300 mA       (until above  7.0)
 *       <   0.0 stop charging (resume above  2.0)
 *     "stop" puts the charger in buck mode (system powered from USB, battery
 *     idle); the temperature also goes to the fuel gauge module
 *     (parameters/temp) so the battery reports TEMP and HEALTH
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
#include <sys/mman.h>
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
#define TA_CHARGE	2100
#define MIN_INPUT	300
#define STEP		25

static int fd;
static volatile unsigned int *adc;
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

/* --- battery temperature: Exynos ADC v3 at 0x120A0000, channel 1 --- */
#define ADC_BASE	0x120a0000
#define ADC_CON1	(0x00 / 4)	/* bit 0 EN_START */
#define ADC_CON2	(0x04 / 4)	/* bits 6:4 C_TIME, bits 3:0 channel */
#define ADC_DAT		(0x08 / 4)	/* bit 31 conversion done, bits 11:0 data */
#define ADC_INT_ST	(0x14 / 4)
#define ADC_CH_BATT	1
#define TEMP_UNKNOWN	(-1000)

/* stock battery,temp_table_adc / temp_table_data (0.1 C) */
static const int bat_adc[] = {
	0x13f, 0x1af, 0x1d6, 0x2ae, 0x2d6, 0x2e7, 0x33b, 0x354, 0x38c, 0x3c7, 0x40b,
	0x443, 0x485, 0x4c1, 0x578, 0x64c, 0x720, 0x809, 0x8fd, 0x9e8, 0xac3, 0xb0f,
	0xb8f, 0xbc4, 0xc1e, 0xc52, 0xc68, 0xc9d, 0xcd4, 0xd2b, 0xd70, 0xde7, 0xe5c,
};
static const int bat_temp[] = {
	900, 800, 750, 650, 620, 600, 580, 570, 550, 530, 510,
	490, 470, 450, 400, 350, 300, 250, 200, 150, 100, 80,
	50, 30, 10, 0, -10, -30, -50, -70, -100, -150, -200,
};
#define NTEMP	(int)(sizeof(bat_adc) / sizeof(bat_adc[0]))

static int adc_open(void)
{
	int mfd = open("/dev/mem", O_RDWR | O_SYNC);
	void *p;

	if (mfd < 0)
		return -1;
	p = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, ADC_BASE);
	close(mfd);
	if (p == MAP_FAILED)
		return -1;
	adc = p;
	return 0;
}

static int adc_convert(int ch)
{
	unsigned int d = 0;
	int i;

	adc[ADC_CON2] = (6 << 4) | ch;
	adc[ADC_CON1] = adc[ADC_CON1] | 1;
	for (i = 0; i < 10000; i++) {
		d = adc[ADC_DAT];
		if (d >> 31)
			break;
	}
	adc[ADC_INT_ST] = 1;
	return d >> 31 ? (int)(d & 0xfff) : -1;
}

/* battery temperature in 0.1 C, TEMP_UNKNOWN if the ADC does not answer */
static int battery_temp(void)
{
	int v[3], i, j, t;

	if (!adc)
		return TEMP_UNKNOWN;
	for (i = 0; i < 3; i++) {
		v[i] = adc_convert(ADC_CH_BATT);
		if (v[i] < 0)
			return TEMP_UNKNOWN;
		for (j = i; j > 0 && v[j] < v[j - 1]; j--)
			t = v[j], v[j] = v[j - 1], v[j - 1] = t;
	}
	t = v[1];			/* median of 3 */
	if (t <= bat_adc[0])
		return bat_temp[0];
	if (t >= bat_adc[NTEMP - 1])
		return bat_temp[NTEMP - 1];
	for (i = 0; t > bat_adc[i + 1]; i++)
		;
	return bat_temp[i] + (bat_temp[i + 1] - bat_temp[i]) * (t - bat_adc[i]) /
	       (bat_adc[i + 1] - bat_adc[i]);
}

/* temperature bands, coldest first; NORMAL is the middle */
enum band { COLD, COOL2, COOL1, NORMAL, WARM, HOT };
static const int band_edge[] = { 0, 50, 150, 410, 500 };	/* 0.1 C */
static const char *const band_name[] = {
	"cold (< 0 C): not charging", "cool (< 5 C): 300 mA", "cool (< 15 C): 700 mA",
	"normal", "warm (>= 41 C): 1050 mA", "hot (>= 50 C): not charging",
};
#define HYST	20

static enum band band_of(int t)
{
	enum band b = COLD;

	while (b < HOT && t >= band_edge[b])
		b++;
	return b;
}

/* moving back towards NORMAL needs the temperature 2 C past the edge */
static enum band next_band(enum band cur, int t)
{
	enum band b = band_of(t);

	if (cur < NORMAL && b > cur)
		b = band_of(t - HYST) > cur ? band_of(t - HYST) : cur;
	else if (cur > NORMAL && b < cur)
		b = band_of(t + HYST) < cur ? band_of(t + HYST) : cur;
	return b;
}

static int band_limit(enum band b, int base)
{
	static const int cap[] = { 0, 300, 700, 1 << 30, 1050, 0 };

	return cap[b] < base ? cap[b] : base;
}

#define TEMP_PARAM "/sys/module/a40_s2mu106_fg/parameters/temp"
static void report_temp(int t)
{
	FILE *f = fopen(TEMP_PARAM, "w");

	if (f) {
		fprintf(f, "%d\n", t);
		fclose(f);
	}
}

static void charging(int on)
{
	int ctrl0 = rd(CHG_CTRL0);

	if (ctrl0 >= 0 && (ctrl0 & 0x0f) != (on ? 3 : 1))
		upd(CHG_CTRL0, 0x0f, on ? 3 : 1);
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
	enum band band = NORMAL, last_band = NORMAL;
	int temp = TEMP_UNKNOWN, applied = -1;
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
	if (adc_open() < 0)
		perror("a40-charger: /dev/mem (no battery temperature)");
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
		if (tick % 5 == 0) {		/* battery temperature every 10 s */
			int t = battery_temp();

			if (t != TEMP_UNKNOWN) {
				if (temp == TEMP_UNKNOWN)
					logf_("battery %d.%d C", t / 10, abs(t % 10));
				temp = t;
				band = next_band(band, t);
				report_temp(t);
			}
		}
		if (band != last_band) {
			logf_("battery %d.%d C: %s", temp / 10, abs(temp % 10), band_name[band]);
			last_band = band;
			applied = -1;
		}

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
				logf_("computer USB port: input %d mA", PC_INPUT);
			} else if (kind == TA) {
				set_input(TA_INPUT);
				logf_("charger: input %d mA", TA_INPUT);
			} else {
				logf_("no input");
			}
			last = kind;
			ivr_count = 0;
			applied = -1;
		}
		/* charge current: source default capped by the temperature band */
		if (kind != NONE && applied < 0) {
			int lim = band_limit(band, kind == PC ? PC_CHARGE : TA_CHARGE);

			if (lim > 0) {
				set_charge(lim);
				charging(1);
				logf_("charge %d mA", lim);
			} else {
				charging(0);
				logf_("charging paused (battery temperature)");
			}
			applied = lim;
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
	charging(1);	/* never leave the charger paused behind us */
	return 0;
}
