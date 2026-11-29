// SPDX-License-Identifier: GPL-2.0
// Galaxy A40 mic bring-up: hold a capture on hw:A40,0 open (build: gcc -O2 -o a40-caphold a40-caphold.c -lasound)
/* Start a 48 kHz S16 stereo capture on hw:A40,0, read whatever arrives for N seconds, report frames. */
#include <alsa/asoundlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
int main(int argc, char **argv) {
	int secs = argc > 1 ? atoi(argv[1]) : 10; const char *out = argc > 2 ? argv[2] : NULL;
	snd_pcm_t *p; snd_pcm_hw_params_t *hw; short buf[4096]; long total = 0;
	FILE *f = out ? fopen(out, "wb") : NULL;
	if (snd_pcm_open(&p, "hw:A40,0", SND_PCM_STREAM_CAPTURE, SND_PCM_NONBLOCK) < 0) { perror("open"); return 1; }
	snd_pcm_hw_params_alloca(&hw); snd_pcm_hw_params_any(p, hw);
	snd_pcm_hw_params_set_access(p, hw, SND_PCM_ACCESS_RW_INTERLEAVED);
	snd_pcm_hw_params_set_format(p, hw, SND_PCM_FORMAT_S16_LE);
	snd_pcm_hw_params_set_channels(p, hw, 2); snd_pcm_hw_params_set_rate(p, hw, 48000, 0);
	snd_pcm_hw_params_set_period_size(p, hw, 960, 0); snd_pcm_hw_params_set_periods(p, hw, 8, 0);
	if (snd_pcm_hw_params(p, hw) < 0) { fprintf(stderr, "hw_params failed\n"); return 1; }
	snd_pcm_prepare(p); snd_pcm_start(p);
	time_t end = time(NULL) + secs;
	while (time(NULL) < end) {
		snd_pcm_sframes_t n = snd_pcm_readi(p, buf, 2048);
		if (n > 0) { total += n; if (f) fwrite(buf, 4, n, f); }
		else if (n == -EPIPE) { snd_pcm_prepare(p); snd_pcm_start(p); }
		usleep(5000);
	}
	printf("frames read: %ld\n", total);
	if (f) fclose(f);
	snd_pcm_close(p); return 0;
}
