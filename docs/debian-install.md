# Debian 13 on the MiTAC N564 — install notes

## Images
- Boot image: zImage + appended N564 DTB + empty initramfs (`tools/mkbootimg.py`), cmdline
  `root=/dev/mmcblk0p30 rootfstype=ext4 rootwait rw console=tty0 fbcon=rotate:1 loglevel=4`
- System image: 2000 MiB ext4 (label `n564root`) for userdata (p30), Android sparse format with RAW + DONT_CARE chunks only

## Stock bootloader flashing behaviour
- `max-download-size` 0x6ff00000 (~1.8 GB): the image arrives in one transfer
- A 12 GB filesystem converted with `img2simg` (FILL chunks) hung at "Writing 'userdata'" for 30+ minutes. A 2 GB filesystem with basic chunks flashed fine
- Newer fastboot clients print harmless "fetch:super … unknown command" and "skip avb footer" warnings

## Base system
- Debian 13 trixie armhf `default` rootfs from images.linuxcontainers.org
- That container image lacks kmod, e2fsprogs, openssh-server, wpasupplicant, iw, util-linux-extra (hwclock) and systemd-timesyncd; install them once the tablet is online
- The archive is extracted inside the image by a chrooted static ARM busybox so its absolute symlinks never resolve on the build host
- Kernel modules go to `/usr/lib/modules`; `depmod` runs on the build host

## Configuration in the overlay
- Logins `debian` / `root`, password `n564` — change it
- `n564-usb-gadget.service`: configfs gadget with ACM (`ttyGS0`, serial getty) + NCM (`usb0`)
- systemd-networkd: `usb0` static 172.16.42.1/24 plus DHCP (works with macOS Internet Sharing), `wlan0` DHCP; `systemd-networkd-wait-online` masked
- `n564-firstboot.service` (one-shot): copies Wi-Fi firmware from modem/system/persist, writes a stable `wlan0` MAC, loads the Wi-Fi modules, grows the root filesystem if `resize2fs` is installed
- Android `system`, `modem` and `persist` are left in place

## Known issues
- RTC may have lost its time → apt "signature not live until …". Set the date manually, then install `systemd-timesyncd`
- The serial login prompt receives terminal size-query replies when `screen` connects; press Enter first
- No GPU acceleration: use `WLR_RENDERER=pixman` for wlroots compositors

## Touchscreen desktop (sway + wvkbd)
```sh
sudo apt install sway foot wvkbd fonts-dejavu-core
```
`~/.config/sway/config`:
```
output * transform 90
exec foot
exec wvkbd-mobintl -L 220
```
Start with `WLR_RENDERER=pixman WLR_NO_HARDWARE_CURSORS=1 sway` (e.g. from `~/.bash_profile` on tty1 with getty autologin).
