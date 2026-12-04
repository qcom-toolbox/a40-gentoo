// SPDX-License-Identifier: GPL-2.0
/*
 * a40-vibrate: buzz the Galaxy A40 for MS milliseconds through the standard
 * Linux force-feedback API (the "a40-vibrator" device from a40-haptic).
 * Usage: a40-vibrate [MS]   (default 200)
 */
#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	int ms = argc > 1 ? atoi(argv[1]) : 200, fd = -1;
	struct ff_effect e;
	struct input_event play;
	struct dirent *d;
	DIR *dir = opendir("/dev/input");
	char path[300], name[64];

	while (dir && (d = readdir(dir))) {
		if (strncmp(d->d_name, "event", 5))
			continue;
		snprintf(path, sizeof(path), "/dev/input/%s", d->d_name);
		fd = open(path, O_RDWR);
		if (fd < 0)
			continue;
		if (ioctl(fd, EVIOCGNAME(sizeof(name)), name) > 0 && !strcmp(name, "a40-vibrator"))
			break;
		close(fd);
		fd = -1;
	}
	if (dir)
		closedir(dir);
	if (fd < 0) {
		fprintf(stderr, "a40-vibrate: no a40-vibrator device (is a40-haptic running?)\n");
		return 1;
	}
	memset(&e, 0, sizeof(e));
	e.type = FF_RUMBLE;
	e.id = -1;
	e.u.rumble.strong_magnitude = 0xffff;
	e.replay.length = ms;
	if (ioctl(fd, EVIOCSFF, &e) < 0) {
		perror("EVIOCSFF");
		return 1;
	}
	memset(&play, 0, sizeof(play));
	play.type = EV_FF;
	play.code = e.id;
	play.value = 1;
	if (write(fd, &play, sizeof(play)) != sizeof(play)) {
		perror("play");
		return 1;
	}
	usleep((ms + 50) * 1000);
	ioctl(fd, EVIOCRMFF, e.id);
	close(fd);
	return 0;
}
