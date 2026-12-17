# Cross-build the boot animation (static, so it runs on any Debian armhf)
CC = arm-linux-gnueabihf-gcc
CFLAGS = -O3 -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -Wall

n564-bootanim: n564-bootanim.c
	$(CC) $(CFLAGS) -static -o $@ $< -lm
	arm-linux-gnueabihf-strip $@

layers:
	python3 make-bootanim.py out

clean:
	rm -f n564-bootanim
	rm -rf out
