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

## GPU
- Copy `a300_pm4.fw` and `a300_pfp.fw` from the stock system partition (`/etc/firmware/` on mmcblk0p21) to `/lib/firmware/qcom/`
- `eglinfo.arm-linux-gnueabihf -B -p surfaceless` reports `FD305`, OpenGL ES 3.0
- sway on the GPU: `WLR_RENDERER=gles2 WLR_RENDER_DRM_DEVICE=/dev/dri/renderD128` (display stays on simpledrm; frames are copied)

## First steps on the device (order matters)
1. `sudo resize2fs /dev/mmcblk0p30` — the image is 2 GB; installing packages before growing it fills the disk and leaves apt with unmet dependencies (fix: `sudo apt --fix-broken install`)
2. Set the clock: `date -u +"%Y-%m-%d %H:%M:%S"` on the Mac, `sudo date -u -s "…"` on the tablet
3. `sudo n564-setup` (it also grows the filesystem first since commit 901700c), then `sudo n564-setup wifi SSID PASSWORD`
4. `passwd`, `sudo passwd root`, reboot

## Desktops
- `n564-setup`: sway in tabbed layout (tap tabs to switch apps) + waybar button bar (Apps, Keyboard, workspaces, clock, Wi-Fi, battery, Close) + wofi launcher + wvkbd, autologin on tty1. Volume-up toggles the keyboard, volume-down opens the launcher
- Sxmo (Debian sxmo-utils 1.12 via `sxmo.service`) was tried and put the tablet in a reboot loop; dropped
- Phosh was tried and dropped: its GTK4 apps (phosh-tour, gnome-control-center) hang the Adreno 304 (`hangcheck detected gpu lockup`), which kills phoc when it renders on the GPU, and CPU rendering is too slow. GTK4 apps are kept off the GPU with `GSK_RENDERER=cairo` and `GDK_DISABLE=gl,vulkan` in `/etc/environment`. phoc.ini uses `rotate = 90`, not `transform`

## Renderer
- sway draws with the CPU (pixman) by default: the GPU path (gles2 + simpledrm copy) left artifacts when typing on one unit. `n564-renderer` shows the choice, `n564-renderer gpu` / `cpu` switch and restart the desktop

## Known issues
- RTC may have lost its time → apt "signature not live until …". Set the date manually, then install `systemd-timesyncd`
- The serial login prompt receives terminal size-query replies when `screen` connects; press Enter first
- No display-engine (MDP3) driver: no screen blanking / brightness control from DRM yet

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

## Camera (rear, 8 MP OV8856)

Needs kernel build #14 or later: boot `n564-debian-boot-v12.img` plus
`n564-modules-v10.tar.gz` (unpack into `/usr/lib/modules`). Then:

```sh
sudo n564-camera-setup     # libcamera, GStreamer, photo tool deps, udev rule
# log out and back in (or reboot) so the video group applies
cam -l                     # should list the ov8856 camera
n564-photo                 # saves ~/Pictures/IMG_<date>_<time>.jpg
n564-photo --view          # same, then opens it in swayimg
n564-photo --preview       # slow live view
```

"Take Photo" also appears in the Apps menu. Photos are 1640x1232. Auto
exposure and white balance run on the CPU, so a photo takes several seconds.

## GPS

Needs boot v13 or later (the device tree's `memshare` node gives the modem's
GPS engine the 2 MiB it asks for; without it no satellites are ever seen).
`n564-setup` enables the chain: rmtfs → n564-gnss (QMI LOC → `/run/gnss-nmea`)
→ gpsd (`gpsd.socket` on port 2947). Outdoors a cold start takes about a minute.

```sh
gpspipe -r -n 20 | grep -E 'GSV|GGA'   # satellites and fix
cgps -s                                 # live view
```

Troubleshooting:
- `"devices":[]` in `gpspipe` output: gpsd started before `/run/gnss-nmea`
  existed. The gpsd drop-in in `/etc/systemd/system/gpsd.service.d/` makes it
  wait; `sudo systemctl restart gpsd` fixes it by hand
- "connection refused" from gpsd clients: `gpsd.socket` is stopped;
  `sudo systemctl start gpsd.socket n564-gnss gpsd`
- Engine-level view: `sudo python3 tools/n564-gnss-diag` (stop gpsd and
  n564-gnss first; it prints how to restore them)
- Set the timezone once: `sudo timedatectl set-timezone America/Los_Angeles`
