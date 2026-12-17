// SPDX-License-Identifier: GPL-2.0-only
/*
 * n564-bootanim: boot animation for the MiTAC N564, drawn on /dev/fb0.
 *
 * The picture is the boot logo's glowing topographic contour lines. A band
 * of light climbs through the contour levels, low ground to high, again and
 * again, while the rest of the map breathes softly. It starts right after
 * the display driver loads (n564-bootanim.service) and keeps drawing until
 * the home screen is up (sway then owns the display, so there is no gap),
 * or until the timeout, when it gives the console back.
 *
 * Three layers, made once by tools/make-bootanim.py from the same seed as the
 * logo, 600x1024:
 *   base.rgb   the logo, dimmed      (R,G,B bytes)
 *   lines.u8   how much of a line each pixel is (0..255, with its glow)
 *   elev.u8    the height of the terrain under each pixel (0..255)
 *
 * The console on tty1 is put in graphics mode (KD_GRAPHICS) so getty and
 * kernel messages do not draw over the animation.
 *
 *   n564-bootanim [--until FILE] [--timeout S] [--dir DIR] [--frames N]
 *     --until    stop 2 s after FILE exists (the home screen's pid file)
 *     --frames   draw N frames into a PPM sequence (testing, no fb)
 */
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <linux/fb.h>
#include <linux/kd.h>
#include <math.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define W 600
#define H 1024
#define FPS 20

static volatile sig_atomic_t stop;
static void on_signal(int s) { (void)s; stop = 1; }

static double now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void *load(const char *dir, const char *name, size_t size)
{
	char path[512];
	snprintf(path, sizeof path, "%s/%s", dir, name);
	FILE *f = fopen(path, "rb");
	if (!f) {
		fprintf(stderr, "n564-bootanim: %s: %s\n", path, strerror(errno));
		exit(1);
	}
	void *buf = malloc(size);
	if (!buf || fread(buf, 1, size, f) != size) {
		fprintf(stderr, "n564-bootanim: %s: short file\n", path);
		exit(1);
	}
	fclose(f);
	return buf;
}

static int exists_glob(const char *pat)
{
	glob_t g;
	int r = glob(pat, 0, NULL, &g) == 0 && g.gl_pathc > 0;
	globfree(&g);
	return r;
}

/* Brightness of the light band for every elevation (0..255) at time t. */
static void make_lut(double t, uint16_t *lut, uint16_t *base_k)
{
	double period = 3.2;                          /* one climb, seconds */
	double p = fmod(t, period) / period * 1.5 - 0.25;  /* band centre, elevation 0..1 */
	double width = 0.09;
	double breathe = 0.80 + 0.20 * sin(t * 2 * M_PI / 4.0);
	double fade = t < 0.8 ? t / 0.8 : 1.0;        /* fade in from black */
	for (int e = 0; e < 256; e++) {
		double d = (e / 255.0 - p) / width;
		double band = exp(-d * d);                /* the climbing light */
		double trail = (e / 255.0 < p) ? 0.18 * exp(-(p - e / 255.0) / 0.35) : 0;
		double v = (0.30 * breathe + 1.6 * band + trail) * fade;
		lut[e] = (uint16_t)(v * 256 > 1023 ? 1023 : v * 256);
	}
	*base_k = (uint16_t)(256 * fade * (0.75 + 0.25 * breathe));
}

int main(int argc, char **argv)
{
	const char *dir = "/usr/local/share/n564/bootanim";
	const char *until = NULL;
	double timeout = 90;
	int frames = 0;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--until") && i + 1 < argc)
			until = argv[++i];
		else if (!strcmp(argv[i], "--timeout") && i + 1 < argc)
			timeout = atof(argv[++i]);
		else if (!strcmp(argv[i], "--dir") && i + 1 < argc)
			dir = argv[++i];
		else if (!strcmp(argv[i], "--frames") && i + 1 < argc)
			frames = atoi(argv[++i]);
		else {
			fprintf(stderr, "usage: n564-bootanim [--until FILE] [--timeout S] [--dir DIR] [--frames N]\n");
			return 2;
		}
	}
	const uint8_t *base = load(dir, "base.rgb", W * H * 3);
	const uint8_t *lines = load(dir, "lines.u8", W * H);
	const uint8_t *elev = load(dir, "elev.u8", W * H);
	static const int accent[3] = {86, 240, 160};

	signal(SIGTERM, on_signal);
	signal(SIGINT, on_signal);

	uint8_t *fb = NULL, *test = NULL;
	int fd = -1, tty = -1, bpp = 32, stride = W * 4, xres = W, yres = H;
	int ro = 16, go = 8, bo = 0, rl = 8, gl = 8, bl = 8;      /* channel offsets and lengths */
	size_t fblen = 0;
	if (frames) {
		test = malloc(W * H * 3);
	} else {
		for (int tries = 0; tries < 50 && fd < 0; tries++) {   /* the driver may still be loading */
			fd = open("/dev/fb0", O_RDWR);
			if (fd < 0)
				usleep(100000);
		}
		if (fd < 0) {
			perror("n564-bootanim: /dev/fb0");
			return 1;
		}
		struct fb_var_screeninfo v;
		struct fb_fix_screeninfo fx;
		if (ioctl(fd, FBIOGET_VSCREENINFO, &v) || ioctl(fd, FBIOGET_FSCREENINFO, &fx)) {
			perror("n564-bootanim: fb info");
			return 1;
		}
		bpp = v.bits_per_pixel;
		ro = v.red.offset; go = v.green.offset; bo = v.blue.offset;
		rl = v.red.length; gl = v.green.length; bl = v.blue.length;
		stride = fx.line_length;
		xres = v.xres;
		yres = v.yres;
		fblen = fx.smem_len;
		if (bpp != 32 && bpp != 16) {
			fprintf(stderr, "n564-bootanim: %d bpp not supported\n", bpp);
			return 1;
		}
		fb = mmap(NULL, fblen, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		if (fb == MAP_FAILED) {
			perror("n564-bootanim: mmap");
			return 1;
		}
		tty = open("/dev/tty1", O_RDWR | O_NOCTTY);
		if (tty >= 0)
			ioctl(tty, KDSETMODE, KD_GRAPHICS);      /* keep text off the screen */
		memset(fb, 0, fblen);
	}
	int ox = (xres - W) / 2, oy = (yres - H) / 2;     /* centre if the fb is larger */
	if (ox < 0) ox = 0;
	if (oy < 0) oy = 0;
	int cw = xres < W ? xres : W, ch = yres < H ? yres : H;

	uint16_t lut[256], base_k;
	double t0 = now(), seen = 0;
	for (int n = 0; !stop; n++) {
		double t = frames ? n / (double)FPS : now() - t0;
		if (frames && n >= frames)
			break;
		make_lut(t, lut, &base_k);
		for (int y = 0; y < ch; y++) {
			const uint8_t *b = base + (size_t)y * W * 3;
			const uint8_t *l = lines + (size_t)y * W;
			const uint8_t *e = elev + (size_t)y * W;
			uint8_t *row = test ? test + (size_t)y * W * 3 : fb + (size_t)(y + oy) * stride;
			for (int x = 0; x < cw; x++) {
				unsigned glow = (unsigned)l[x] * lut[e[x]] >> 8;          /* 0..1020 */
				int c[3];
				for (int k = 0; k < 3; k++) {
					int v = (b[x * 3 + k] * base_k >> 8) + (int)(accent[k] * glow >> 8);
					c[k] = v > 255 ? 255 : v;
				}
				if (test) {
					uint8_t *p = row + x * 3;
					p[0] = c[0]; p[1] = c[1]; p[2] = c[2];
				} else {
					uint32_t px = (uint32_t)(c[0] >> (8 - rl)) << ro | (uint32_t)(c[1] >> (8 - gl)) << go |
						      (uint32_t)(c[2] >> (8 - bl)) << bo;
					if (bpp == 32)
						((uint32_t *)row)[x + ox] = px;
					else
						((uint16_t *)row)[x + ox] = (uint16_t)px;
				}
			}
		}
		if (test) {
			char path[64];
			snprintf(path, sizeof path, "frame%03d.ppm", n);
			FILE *f = fopen(path, "wb");
			fprintf(f, "P6\n%d %d\n255\n", W, H);
			fwrite(test, 1, W * H * 3, f);
			fclose(f);
			continue;
		}
		double el = now() - t0;
		if (until && !seen && (until[0] ? (strchr(until, '*') ? exists_glob(until) : access(until, F_OK) == 0) : 0))
			seen = el;
		if (seen && el - seen > 2.0)
			break;                                /* the home screen is up: sway shows it */
		if (el > timeout)
			break;
		double next = (n + 1) / (double)FPS;
		if (next > el)
			usleep((useconds_t)((next - el) * 1e6));
	}
	if (fb && !seen) {
		/* no desktop came: give the console back */
		memset(fb, 0, fblen);
		if (tty >= 0)
			ioctl(tty, KDSETMODE, KD_TEXT);
	}
	return 0;
}
