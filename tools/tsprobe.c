// SPDX-License-Identifier: GPL-2.0-only
// tsprobe: try touch power/reset combinations on the MiTAC N564 and report
// which one makes the controller answer on I2C. Holds the winning GPIO state
// (keeps running) and rebinds the ilitek_ts driver.
#include <fcntl.h>
#include <linux/gpio.h>
#include <linux/i2c-dev.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define EN_GPIO 72
#define RST_GPIO 12

static int find_tlmm(void)
{
	char path[64];
	for (int i = 0; i < 8; i++) {
		snprintf(path, sizeof(path), "/dev/gpiochip%d", i);
		int fd = open(path, O_RDWR);
		if (fd < 0)
			continue;
		struct gpiochip_info info = {0};
		if (!ioctl(fd, GPIO_GET_CHIPINFO_IOCTL, &info) && info.lines > 100)
			return fd;
		close(fd);
	}
	return -1;
}

static int req_line(int chip, int off, int val, const char *name)
{
	struct gpio_v2_line_request r;
	memset(&r, 0, sizeof(r));
	r.offsets[0] = off;
	r.num_lines = 1;
	r.config.flags = GPIO_V2_LINE_FLAG_OUTPUT;
	r.config.num_attrs = 1;
	r.config.attrs[0].attr.id = GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES;
	r.config.attrs[0].attr.values = val ? 1 : 0;
	r.config.attrs[0].mask = 1;
	strncpy(r.consumer, name, sizeof(r.consumer) - 1);
	if (ioctl(chip, GPIO_V2_GET_LINE_IOCTL, &r) < 0)
		return -1;
	return r.fd;
}

static void set_line(int fd, int val)
{
	struct gpio_v2_line_values v = { .bits = val ? 1 : 0, .mask = 1 };
	ioctl(fd, GPIO_V2_LINE_SET_VALUES_IOCTL, &v);
}

static int probe(int bus, int addr)
{
	char path[32];
	snprintf(path, sizeof(path), "/dev/i2c-%d", bus);
	int fd = open(path, O_RDWR);
	if (fd < 0)
		return -1;
	unsigned char b;
	int ok = ioctl(fd, I2C_SLAVE_FORCE, addr) == 0 && read(fd, &b, 1) == 1;
	close(fd);
	return ok;
}

static int find_bus(void)
{
	/* the touch controller sits on the QUP at 78b9000 */
	for (int i = 0; i < 8; i++) {
		char p[96], l[128];
		snprintf(p, sizeof(p), "/sys/bus/i2c/devices/i2c-%d/device", i);
		ssize_t n = readlink(p, l, sizeof(l) - 1);
		if (n > 0) {
			l[n] = 0;
			if (strstr(l, "78b9000"))
				return i;
		}
	}
	return 1;
}

int main(void)
{
	FILE *log = fopen("/tmp/tsprobe", "w");
	int chip = find_tlmm();
	if (chip < 0) {
		fprintf(log, "no tlmm gpiochip\n");
		return 1;
	}
	int bus = find_bus();
	int en = req_line(chip, EN_GPIO, 0, "ts-en");
	int rst = req_line(chip, RST_GPIO, 0, "ts-rst");
	if (en < 0 || rst < 0) {
		fprintf(log, "gpio request failed en=%d rst=%d\n", en, rst);
		fclose(log);
		return 1;
	}

	int win_en = -1, win_addr = 0;
	for (int pol = 1; pol >= 0 && win_en < 0; pol--) {
		/* power off, then on with this polarity, then reset pulse */
		set_line(en, !pol);
		set_line(rst, 0);
		usleep(100000);
		set_line(en, pol);
		usleep(50000);
		set_line(rst, 1);
		usleep(20000);
		set_line(rst, 0);
		usleep(20000);
		set_line(rst, 1);
		usleep(300000);
		int a41 = probe(bus, 0x41), a20 = probe(bus, 0x20);
		fprintf(log, "en=%d: 0x41=%s 0x20=%s; ", pol,
			a41 > 0 ? "ACK" : "nack", a20 > 0 ? "ACK" : "nack");
		fflush(log);
		if (a41 > 0) { win_en = pol; win_addr = 0x41; }
		else if (a20 > 0) { win_en = pol; win_addr = 0x20; }
	}

	if (win_en >= 0) {
		set_line(en, win_en);
		fprintf(log, "=> chip @0x%02x with en=%d; ", win_addr, win_en);
		if (win_addr == 0x41) {
			char dev[16];
			snprintf(dev, sizeof(dev), "%d-0041", bus);
			FILE *b = fopen("/sys/bus/i2c/drivers/ilitek_ts/bind", "w");
			if (b) {
				fputs(dev, b);
				int r = fclose(b);
				fprintf(log, "bind %s: %s", dev, r == 0 ? "ok" : "FAILED");
			}
		}
	} else {
		fprintf(log, "=> no answer either way (en left high)");
		set_line(en, 1);
	}
	fprintf(log, "\n");
	fclose(log);

	/* keep the GPIO lines requested so their state persists */
	for (;;)
		pause();
}
