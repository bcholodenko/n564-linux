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
- sway draws with the CPU (pixman) by default. `n564-renderer gpu` switches to the Adreno: with n564-mdp3-drm reporting a name from Mesa's kmsro list (`/etc/modprobe.d/n564-display.conf`: `drm_name=mxsfb-drm`), Mesa allocates scanout buffers on the display driver and freedreno renders into them, no copy. (The older GPU path, gles2 + a copy into simpledrm, left artifacts.) `n564-session` starts sway from tty1 and falls back to CPU drawing if a GPU start dies within 20 s (`/tmp/sway-gpu-failed.log`); `n564-renderer` shows the choice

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

**Camera app** (`n564-camera`, "Camera" on the home screen): full-screen live
view (about 8 fps, every 4th pixel), big shutter button, photos in
`~/Pictures` as 1632x1232 JPEGs with the date and, when gpsd has a fix, the GPS
position in EXIF; tap the thumbnail for the gallery (swipe, delete with a
second tap). ROT turns the picture for the way the tablet is held; each
orientation is remembered in `~/.config/n564-camera.json`. The camera stops
while the app is in the background or the gallery is open (the software ISP
keeps a CPU core busy). Both preview and photos get per-channel auto levels,
because libcamera has no tuning for this sensor (green cast). `n564-camera
--test` runs with a synthetic picture on a PC. `n564-camera-setup` adds the
menu entry (it replaces the old "Take Photo").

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

## Boot logo

The "android" logo at power-on comes from MiTAC's bootloader. It does not use
the Qualcomm `splash` partition (that was blank from the factory and is
ignored): it loads `/Pic/UT/utlogo_h.bmp` from the ext4 **`reserved`**
partition (p29), or `utlogo_v.bmp` on board subtype 11 when a portrait flag is
set. The file must be a 24-bit bottom-up BMP with a 54-byte header; it is
centred on the 600x1024 framebuffer, and "android" is shown when it is missing.
(Found by disassembling aboot: the function at 0x8f636a04 calls the file
loader with "reserved" and the BMP path.)

`tools/n564-splash` writes the glowing-topo design (`docs/n564-splash.png`):

```sh
sudo install -m 755 tools/n564-splash /usr/local/sbin/
sudo n564-splash utlogo            # both BMPs, 600x1024, into reserved:/Pic/UT/
sudo n564-splash utlogo --remove   # back to "android"
n564-splash make logo.png          # just the picture
```

Verified on unit 2 (10.127.1.205): the green topo logo shows at power-on.
`reserved` already holds MiTAC's factory `/Pic/UT/utlogo.bmp` (an older file
name this bootloader no longer asks for); `utlogo` only adds the two new files
next to it. Run the tool with `sudo`: `/usr/local/sbin` is not on a normal
user's PATH. By hand: mount `/dev/mmcblk0p29`, copy a 600x1024 24-bit BMP to
`Pic/UT/utlogo_h.bmp` and `utlogo_v.bmp`, unmount. The
tool's `set`/`default`/`restore` commands still write the Qualcomm `splash`
partition, which this bootloader ignores.

## Clock from GPS

The tablet keeps no time while off (the PMIC RTC restarts at 1970); systemd
restores the time saved at the last shutdown, and `systemd-timesyncd` corrects
it when there is internet. Offline, `n564-gps-time.service` sets the clock
from GPS: it watches gpsd, and once three fixes agree it steps the clock if it
is more than 1 s off (more than 30 s when NTP is synchronised, so NTP stays in
charge online), then saves the time for the next boot. NMEA time without a PPS
pulse is good to about 0.2 s. `journalctl -u n564-gps-time` shows what it did;
`sudo n564-gps-time --once` waits for a fix and sets the clock once.

**Keeping the time while off.** The PM8916 RTC keeps counting while the
tablet is off (as long as the battery stays connected), but Linux cannot set
it: the secure firmware owns it, and rtc-pm8xxx without `allow-set-time` or an
nvmem offset cell refuses writes, so `hwclock --systohc` fails with "No such
device" and the RTC reads as seconds since the battery was connected
(1970-01-0x). `n564-rtc` stores the difference to real time in
`/var/lib/n564/rtc-offset` whenever the clock is known good (NTP synchronised
or confirmed by GPS; hourly timer, at shutdown and after each GPS check), and
`n564-rtc.service` sets the clock from RTC + offset early at boot. After the
battery is disconnected the counter restarts; the saved offset is then
ignored until NTP or GPS sets the time again. `sudo n564-rtc check` tests the
RTC and hwclock; `n564-rtc status` shows the saved offset.

## Settings and low power mode

The home screen's SETTINGS button opens a full page: Wi-Fi and Bluetooth on/off,
airplane mode, choose a Wi-Fi network, brightness and automatic brightness,
screen-off time (30 s to never), auto-rotate, on-screen keyboard, volume,
mute, test sound, low power mode, battery, restart / power off, time zone,
24-hour clock, what set the clock, storage, and an About page (serial, CPU
speed, memory, Debian and kernel versions, IP and MAC).

The root parts go through `n564-settings-helper` (radios by rfkill, time zone
with timedatectl, low power), which `/etc/sudoers.d/n564-settings` lets the
`sudo` group run without a password; it accepts nothing but those commands.
The screen-off time is kept in `~/.config/n564-settings.json` and applied by
`n564-idle` (swayidle started from the sway config).

Low power mode caps the CPU at 800 MHz (of 1.27 GHz), turns Wi-Fi power saving
on and Bluetooth off, dims the screen to 30 %, turns it off after 30 s and
makes the home screen poll less. It stays on across reboots
(`n564-lowpower.service`); turning it off puts Bluetooth and Wi-Fi power
saving back as they were. GPS stays on.

## Auto-rotation

Needs boot v15 (BMA253 accelerometer with its mount matrix). `n564-autorotate`
is started from the sway config and turns the desktop with the tablet; the
touchscreen follows (per-orientation libinput calibration matrix). Lying flat
never rotates. "Rotation Lock" in Apps, or `n564-autorotate toggle`, locks it;
`n564-autorotate status` shows the sensor reading and the decision.

Existing installs: copy `debian/overlay/usr/local/bin/n564-autorotate` to
`/usr/local/bin/` (mode 755) and either rerun `sudo n564-setup` or add
`exec n564-autorotate` to `~/.config/sway/config`, then log out and in.

Apps that rotate the screen themselves (Navigator) write their pid to
`$XDG_RUNTIME_DIR/n564-rotation.owner` while they are focused; meanwhile the
daemon only publishes the orientation in `$XDG_RUNTIME_DIR/n564-orientation`,
and puts the desktop right again when the app exits or loses focus.

Touch calibration per orientation (the digitizer reports in the landscape
frame, and wlroots does not turn absolute touch with the output):
landscape `1 0 0 0 1 0`, portrait `0 -1 1 1 0 0` (measured: x = 1 - raw y,
y = raw x), portrait-flipped `0 1 0 -1 0 1`, landscape-flipped
`-1 0 1 0 -1 1`. Matrices with negative numbers must be passed as
`swaymsg -- input type:touch calibration_matrix ...`: without `--` swaymsg
takes `-1` for an option and rejects the command (before 2026-12-11 this left
touch unrotated in portrait).

## Wi-Fi picker

`n564-wifi` is a touch Wi-Fi screen for the desktop: tap the network name in
the top bar (or Apps → Wi-Fi). It scans, shows signal and band, connects
(on-screen keyboard with SHIFT and symbols for the password), forgets saved
networks and joins hidden ones; enterprise (EAP) networks are not supported.
It drives wpa_supplicant through `wpa_cli`, so saved networks live in
`/etc/wpa_supplicant/wpa_supplicant-wlan0.conf` and reconnect after a reboot.

Existing installs, once: copy `n564-wifi` to `/usr/local/bin/` (mode 755), run
`sudo n564-wifi --setup` (adds the control socket for group netdev and restarts
wpa_supplicant: Wi-Fi drops for a few seconds), and rerun `sudo n564-setup` or
add `"on-click": "n564-wifi"` to the network module in `~/.config/waybar/config`.

## Bluetooth

The WCN36xx's Bluetooth comes up as `hci0` (driver `btqcomsmd`), but Linux
cannot read its address, so it stays "unconfigured" (`btmgmt --index 0 config`:
missing public-address). Android kept the factory address in the `persist`
partition as `/.bt_nv.bin`: `01 01 06` followed by the 6 bytes in reverse order
(prefix 00:22:4D = MiTAC). But every unit carries the same default
(00:22:4D:F0:DC:FC), so `n564-bt-addr.service` keeps the prefix and makes the
last three bytes from the serial number (`androidboot.serialno` on the kernel
command line), setting it at boot through the mgmt socket:

```sh
sudo apt install bluez
sudo install -m 755 n564-bt-addr /usr/local/sbin/
sudo cp n564-bt-addr.service /etc/systemd/system/
sudo systemctl enable --now n564-bt-addr
bluetoothctl show
```

Not in this kernel yet: RFCOMM (serial profiles) and BNEP (tethering).

## Audio

Speaker plays on boot v22 and later (kernel #15). How it fits together:

- On MSM8909 the LPASS audio interface belongs to the QDSP6 in the modem
  firmware. Linux sends audio over APR (`qcom,msm8916-qdsp6-sndcard`), and only
  drives the internal digital codec and the PM8916 analog codec. Driving LPASS
  directly (APQ8016 SBC style, boot v18/v19) reset the SoC.
- gcc-msm8909 had no ULTAUDIO clocks: requests for them silently returned dummy
  clocks, so LPASS was never clocked (random SoC resets from Linux, "AHB Bus
  hang is detected" modem crashes from the DSP). Kernel #15 adds them (same
  register layout as MSM8916).
- The DSP does not turn on LPASS's bus clocks itself; `n564-lpass-clocks`
  (`kernel/n564-lpass-clocks`, installed to
  `/lib/modules/$(uname -r)/extra/`, then `depmod`) holds them on, at 66.67 MHz.

Test: `n564-audio-test speaker|headphones|earpiece|mic|info`;
`n564-audio-steps` starts a stream one step at a time. Routing needed for
playback: `PRI_MI2S_RX Audio Mixer MultiMedia1` on, then the codec path
(speaker: `RX3 MIX1 INP1/INP2` = RX1/RX2 and `SPK DAC Switch`; headphones:
`RX1/RX2 MIX1 INP1` and `HPHL`/`HPHR` = Switch). `RX* Digital Volume` 84 is
0 dB.
Built-in microphone: AMIC3 (`ADC2 MUX` = INP3, `DEC1 MUX` = ADC3, `CIC1 MUX` =
AMIC, `ADC3 Volume` 8, `TX1 Digital Volume` 84), recorded through
`MultiMedia2 Mixer TERT_MI2S_TX` on device 1 (`plughw:0,1`). AMIC1 records
nothing on these units.


## microSD card

Works from boot v23: UHS-I SDR104, tested with a 128 GB card on both units.
The slot's 2.95 V card supply is a load switch on GPIO 70 (`sd_vdd`, the stock
`sdhci_power`), not L11, and card detect is GPIO 38, high = card in (pulled
up, as in the stock DT). On boot v22 and older the slot starts but the card
never answers, because it has no power.

Check that a tablet runs v23: `ls /proc/device-tree | grep sd-vdd` prints
`regulator-sd-vdd`. If it doesn't, the flash didn't take (or went to the other
tablet): check `fastboot devices` shows one serial and flash again.

exFAT (the format to share a card with a Mac or PC) is a module (`exfat`,
`nls_utf8`, kernel config from 2026-12-11; the update script installs them for
the #15 kernel) plus `exfatprogs`:

```sh
lsblk -f /dev/mmcblk1                        # current format
sudo mkfs.exfat -L N564SD /dev/mmcblk1p1     # erases the card
```

On a Mac, Disk Utility → Erase → ExFAT, Master Boot Record gives the same
result.

Desktop: `n564-setup` and the update script install PCManFM (GTK3, works well
by touch; avoid Nautilus, GTK4 hangs the GPU) and udiskie, started from the
sway config. A card mounts by itself at `/media/debian/LABEL` when inserted,
owned by the desktop user. Eject in PCManFM or `udiskie-umount -a` before
removing it. Without udiskie:
`sudo mount -o uid=1000,gid=1000 /dev/mmcblk1p1 /media/sd`.

Debug: `echo 'file drivers/mmc/* +p' | sudo tee /sys/kernel/debug/dynamic_debug/control`,
then restart the slot with
`echo 7864900.sdhci | sudo tee /sys/bus/platform/drivers/sdhci_msm/unbind`
followed by the same into `.../bind`, and read `dmesg | grep mmc1`.
`/sys/kernel/debug/regulator/regulator_summary` shows which supply
`7864900.sdhci-vmmc` is on (`sd_vdd` on v23).

## Desktop sound (PipeWire)

`n564-setup` (and the update script) install PipeWire with WirePlumber and the
UCM profile in `/usr/share/alsa/ucm2/conf.d/N564/N564.conf` and
`/usr/share/alsa/ucm2/MiTAC/N564/HiFi.conf`. It holds the routing worked out
with `n564-audio-test`: the HiFi verb connects MultiMedia1 to Primary MI2S and
Tertiary MI2S to MultiMedia2; the devices are Speaker (RX3, fixed at -24 dB
because 0 dB is very loud), Headphones (RX1/RX2 at -20 dB, chosen
automatically when the "Headphone Jack" control reports a plug) and Mic
(AMIC3). PipeWire sets the volume in software, so 100 % is the level
`n564-audio-test speaker` plays at.

Checks:

```sh
alsaucm -c hw:0 list _devices            # Speaker, Headphones, Mic
wpctl status                             # N564 sink and source, * = default
amixer -c 0 cget iface=CARD,name='Headphone Jack'   # values=on with a plug in
```

If the jack control stays "on" with nothing plugged in, PipeWire plays to the
(silent) headphones: pick Speaker with `wpctl` or report the reading.
`n564-audio-test` needs the card to itself: PipeWire releases it after a few
seconds of silence, or `systemctl --user stop pipewire pipewire.socket wireplumber`.

## Home screen (n564-launcher)

`n564-launcher` starts with sway, full screen on its own workspace ("home");
apps open on workspace 1, and closing the last one comes back. It shows clock and battery, volume
and brightness sliders (AUTO hands brightness back to the light sensor;
dragging takes over), Wi-Fi / rotation lock / keyboard / power buttons, the
open windows (tap to switch, x to close) and big tiles for every installed app
(from the `.desktop` files). Long-press a tile to pin it to the top or hide it;
settings are in `~/.config/n564-launcher.json`. The Apps button in the top bar,
the volume readout and the volume-down key bring it back; running it again
only focuses the open one.

No grey desktop between screens: sway starts on the launcher's own
workspace with the launcher full screen from its first frame, the background
is a dark topographic wallpaper (`/usr/local/share/n564/wallpaper.png`), and
the top bar (waybar) is started by the launcher once the home screen is up. The
launcher follows sway's window events: a window opened from the home screen is
moved to workspace 1 as soon as it appears (so the home screen stays in view
while an app starts), and closing the last app returns home at once. Icons
for Camera and Navigator are in `/usr/local/share/icons/hicolor/256x256/apps`
(drawn by `tools/make-art.py`).

In landscape the home screen shows the weather between the clock and the
buttons: one GPS fix when the launcher starts (cached), the nearest town from
Navigator's offline `*.names.sqlite` (else OpenStreetMap Nominatim), and
Open-Meteo's current conditions every 30 minutes (needs internet; °F in US
time zones, else °C, changeable in Settings). Icons are vector drawings
rendered at 4x and scaled down (anti-aliased).

`n564-desktop-config` switches an existing sway/waybar setup over (start the
launcher instead of a terminal, Apps button, volume readout); it is safe to
run again. `n564-launcher --demo --screenshot out.png --size 600x938` draws a
frame with made-up data for testing on a PC.


## Power key, sleep and volume keys

**Power key** (`n564-powerkey`, started from the sway config, reads the
`pm8941_pwrkey` input device): a short press turns the screen off or on;
holding it for 0.8 s turns the screen on and opens the home screen's power
menu (screen off, restart, power off). systemd-logind is told to ignore the key
(`/etc/systemd/logind.conf.d/n564-power.conf`); before this a press powered
the tablet off. `n564-screen on|off|toggle` is the one switch for the screen
(power key, swayidle through `n564-idle`, power menu).

**Sleep** needs boot v25: kernel build #16 with `CONFIG_SUSPEND` (the earlier
kernels could not suspend at all), and MDSS_GDSC marked always-on. On v24 the
tablet slept and woke, but genpd powered the display's power domain off
during suspend: the backlight came back with a black screen, because Linux
(simple-framebuffer, no MDP driver) cannot set the display up again. Its kernel release is
`7.0.0-msm8916-sleep-gea3a5c52f8f6-dirty`, so its modules
(`n564-modules-v11.tar.gz`, including `n564-lpass-clocks` and exFAT) sit
beside the old ones and either boot image keeps working. With "Sleep when the
screen is off" on in Settings, the tablet suspends to idle (s2idle) 15 s after
the screen goes off; the power key wakes it (pm8941_pwrkey is a wake-up
source), a touch does not. It stays awake while sound is playing, someone is
logged in over SSH, Navigator (which records the track) or the camera is open,
or apt is running; `journalctl --user -t n564-powerkey` (or its output in the
sway session log) says why. After a wake-up that was not the power key it goes
back to sleep.

Test first: `sudo n564-sleep test 20` sleeps for 20 s (woken by the RTC
alarm, or press the power key), then reports how long it really slept, the
wake-up IRQ, and whether Wi-Fi, touch, sound, the modem and gpsd came back.
`n564-sleep status` lists the sleep states and wake sources.

**Volume keys** change the volume in 5 % steps (`n564-volume`, also while the
screen is off), with a bar from `wob` (`n564-osd`) in the home screen's
colours. The on-screen keyboard, which volume-up used to toggle, is the
Keyboard button in the top bar and in Settings.


## Display driver (n564-mdp3-drm)

Linux has no driver for the MSM8909's MDP3 display engine, DSI link or panel,
so the screen has been the bootloader's framebuffer shown through simpledrm,
which copies every frame into it. `n564-mdp3-drm` (kernel/n564-mdp3-drm,
boot v24/v25 kernel) keeps the panel, DSI and video timing exactly as the
bootloader set them and only takes over the DMA_P scanout:

- framebuffers in contiguous memory (CMA, CPU-cached; damage is written back
  before a flip), XRGB8888 or RGB888 (bytes B, G, R as measured);
- a flip writes the scanout address (DMA_P 0x90008, stride 0x9000c, format
  in config bits 26:25), which the engine latches at the next frame;
- vblank from the frame start interrupt: GIC SPI 72, enable 0x20, status
  0x24 (0xc000 each frame: bit 14 DMA_P done, bit 15 frame start), clear
  0x28; 60 Hz measured. A timer takes over if the interrupt is silent.

It holds the display clocks from the simple-framebuffer node, then removes
simpledrm (aperture helpers); sway, started later, uses it as card2 with the
pixman renderer. Noticeably quicker than simpledrm. Loaded at boot through
`/etc/modules-load.d/n564-display.conf`; delete that file to go back.

`kernel/n564-mdp3-probe` was the first test: it showed that MDP3 scans out a
Linux-allocated CMA buffer (0xfee00000) in both 24- and 32-bit formats, so
the apps SMMU does not get in the way for CMA memory.

Next: GPU rendering (Adreno 304 / freedreno) into these scanout buffers.
