If you found this project useful and want to support it and future projects: [<img src="https://cdn.buymeacoffee.com/buttons/v2/default-yellow.png" width="150">](https://buymeacoffee.com/bcholodenko)

# Mainline Linux + Debian 13 for the MiTAC N564 tablet

Bring-up of a current Linux kernel (7.0, msm8916-mainline fork) and Debian 13
"trixie" (armhf) on the **MiTAC N564**, a 7" rugged in-vehicle fleet tablet
also sold as the Mio "chiron" / MioWORK F740 family (stock software reports
`ro.product.device=chiron`). Units like these turn up surplus for a few
dollars; this makes them usable as Home Assistant panels, kiosks and small
Linux computers.

> ⚠️ Flashing replaces Android on the device. It worked on the author's unit,
> but you do this at your own risk. Back up every partition first (see below).

## Hardware

| | |
|---|---|
| SoC | Qualcomm APQ8009 (MSM8909 family, Snapdragon 210/212), 4× Cortex-A7, **32-bit only** |
| PMIC | PM8916 (unusual for MSM8909; board is "MSM8909-PM8916 QRD SKUT") |
| RAM / storage | 2 GB / 16 GB eMMC, microSD |
| Display | 7" 1024×600 IPS (kd070d57 DSI panel, natively 600×1024 portrait) |
| Touch | MStar MSG28xx (10-finger) @ I²C 0x26 — some units may have a Zinitix ZT7554 |
| Wi-Fi/BT | Pronto + 48 MHz iris companion (WCN3660B/3680-class), 2.4 + 5 GHz |
| Battery | BQ27541 fuel gauge, SMB358 charger |
| Camera | Rear 8 MP OmniVision OV8856 (2-lane CSI) + Dongwoon DW9714 focus motor |
| Bootloader | Stock Qualcomm aboot, **unlocked from the factory** on the units tested |

Full notes: [`docs/hardware.md`](docs/hardware.md). Debian install details and
pitfalls: [`docs/debian-install.md`](docs/debian-install.md).

## Status

| Feature | Status |
|---|---|
| Boot via stock aboot (`fastboot boot`/`flash boot`) | ✅ no lk2nd required |
| Display | ✅ `n564-mdp3-drm` (boot v24+): our own KMS driver on the bootloader-configured MDP3 scanout, zero-copy flips on the 60 Hz frame interrupt; simple-framebuffer as fallback. sway can draw on the Adreno straight into its scanout buffers (Mesa kmsro, `n564-renderer gpu`) |
| Touchscreen | ✅ MStar MSG28xx (patched `msg2638` driver) |
| Buttons (power, vol±) | ✅ power: short press screen off/on, hold for the power menu (`n564-powerkey`); volume keys change the volume with an on-screen bar |
| Suspend (s2idle) | 🟡 boot v25 (kernel #16, `CONFIG_SUSPEND`, display power domain kept on): sleeps when the screen is off, power key wakes it; opt-in in Settings, test with `sudo n564-sleep test` |
| eMMC | ✅ |
| microSD | ✅ UHS-I SDR104 (boot v23: card supply on GPIO 70); exFAT, auto-mount with udiskie, eject from Files |
| Battery gauge | ✅ BQ27541; warnings at 20 % and 10 %, safe shutdown at 5 % (`n564-battery`, levels in Settings) |
| USB device mode (serial console + network) | ✅ (VBUS-forcing patches, see below) |
| Wi-Fi | ✅ 2.4 + 5 GHz (`wcn36xx`, firmware copied from the stock partitions); network list and passwords in the home screen's Settings › Wi-Fi |
| Charging | ✅ SMB358 driver with stock limits (1.8 A, 4.08 V) |
| GPU (Adreno 304) | ✅ OpenGL ES 3.0 / GL 3.1 via stock Mesa freedreno (reported as FD305), for apps and for sway; glmark2-es2-wayland score 108–109 at 600×1024 fullscreen on both test units; firmware `a300_pm4.fw`/`a300_pfp.fw` from the stock system partition |
| DSI panel / display engine | 🟡 MDP3 has no mainline DRM driver: `n564-mdp3-drm` drives the scanout (DMA_P) only; the DSI link, timing and panel stay as the bootloader set them, so the panel cannot be powered off (screen off = backlight off) |
| Ambient light sensor (RPR-0521), auto-brightness, idle blanking | ✅ |
| GPS (GNSS engine in the modem firmware, via QMI LOC → gpsd) | ✅ GPS + GLONASS + SBAS, cold fix in ~50 s, ±3 m (needs memshare, boot v13+); sets the clock offline (`n564-gps-time`); time kept across power-off via the PMIC RTC counter and a saved offset (`n564-rtc`, the RTC itself cannot be set) |
| Rear camera (OV8856) | ✅ `n564-camera` touch camera app (live view, gallery, GPS EXIF) and `n564-photo` on the command line, via libcamera's software ISP; new camss VFE 3.2 backend. No autofocus |
| Boot | ✅ custom logo from the bootloader, then a boot animation (`n564-bootanim`) until the home screen; boot v26 hides the kernel text |
| Desktop | ✅ touch-friendly sway: `n564-launcher` home screen (full screen, big app tiles, volume/brightness sliders, open windows) with a Settings page (radios, display, sound, low power mode, time zone, storage, about), weather on the landscape home screen (GPS + Open-Meteo), tabbed apps, top bar, on-screen keyboard; GPU or CPU drawing (`n564-renderer`) |
| zram compressed swap | ✅ |
| Accelerometer (Bosch BMA253) | ✅ desktop auto-rotation with the touchscreen following in all four orientations (`n564-autorotate`, applies the mount matrix itself; DT images v15–v18 with a mount-matrix property reset during boot) |
| Magnetometer / compass | ❌ not fitted (the stock DT's AK09911 does not answer) |
| Bluetooth | ✅ controller up (btqcomsmd), address from `n564-bt-addr`; pair, connect and forget devices in Settings › Bluetooth; audio to headphones through PipeWire |
| Audio | 🟡 speaker and built-in mic (AMIC3) work (boot v22+: QDSP6 in the modem + kernel #15 audio clocks + `n564-lpass-clocks`); desktop sound through PipeWire with the N564 UCM profile; headphones untested |
| NFC | ❌ not yet |

## Repository layout

```
kernel/patches/   patch against msm8916-mainline/linux @ ea3a5c52f
kernel/dts/       qcom-msm8909-pm8916.dtsi, qcom-msm8909-gpu.dtsi, qcom-msm8909-mitac-n564.dts
kernel/config-*   full kernel .config used for the Debian install
lk2nd/            optional lk2nd device entry (not needed with stock aboot)
debian/           image build script, overlay (USB gadget, firstboot, networkd)
kernel/n564-mdp3-drm/    KMS driver for the bootloader-configured MDP3 scanout
kernel/n564-mdp3-probe/  test module: MDP3 registers, scanout of a Linux buffer
kernel/n564-lpass-clocks/ keeps the LPASS bus clocks on for audio
tools/            mkbootimg.py (stock-aboot compatible), n564-camtest (raw camera test),
                  tsprobe.c (bring-up helper), make-art.py (icons, wallpaper),
                  update/ (update script for installed tablets),
                  pygame-neon/ (pygame's blitters rebuilt with NEON, sse2neon fix)
test-initramfs/   busybox /init used for RAM-only hardware test images
docs/             hardware notes and Debian install notes
```

## Building

### Kernel

```sh
git clone https://github.com/msm8916-mainline/linux.git && cd linux
git checkout ea3a5c52f
git apply ../n564-linux/kernel/patches/0001-mitac-n564-support.patch
cp ../n564-linux/kernel/config-7.0-n564 .config
export ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf-
make olddefconfig
make -j$(nproc) zImage modules qcom/qcom-msm8909-mitac-n564.dtb
make INSTALL_MOD_PATH=$PWD/../modules INSTALL_MOD_STRIP=1 modules_install
python3 ../n564-linux/tools/mkbootimg.py arch/arm/boot/zImage \
    arch/arm/boot/dts/qcom/qcom-msm8909-mitac-n564.dtb n564-boot.img
```

The stock bootloader only accepts an appended DTB whose `qcom,msm-id`,
`qcom,board-id` and `qcom,pmic-id` match the stock firmware, and it rejects
DTBs listing **more than one** `qcom,board-id` pair — keep exactly one.

### Debian image

Needs root, `qemu-user-static` (with the `qemu-arm` binfmt registered),
`e2fsprogs`, `kmod`, and a static armhf busybox. Debian's container rootfs
comes from images.linuxcontainers.org (`debian/trixie/armhf/default/*/rootfs.tar.xz`).

```sh
sudo BUSYBOX=/path/to/static/busybox MODULES=/path/to/modules \
    debian/build-debian-image.sh rootfs.tar.xz
python3 debian/raw2simg_basic.py ~/n564/out/n564-debian-raw.img n564-userdata.img
```

`raw2simg_basic.py` writes an Android sparse image with only RAW and
DONT_CARE chunks; the stock aboot hung on a 12 GB image made by `img2simg`.
The filesystem is 2 GB and is grown on the device with `resize2fs`.

## Installing

1. **Back up first** (stock Android is a `userdebug` build, so `adb root` works):
   ```sh
   adb root && mkdir backup && cd backup
   for p in $(adb shell 'ls /dev/block/bootdevice/by-name/' | tr -d '\r'); do
     case $p in userdata|cache) continue;; esac
     adb exec-out "cat /dev/block/bootdevice/by-name/$p" > "$p.img"
   done
   ```
2. `adb reboot bootloader`, then:
   ```sh
   fastboot flash userdata n564-userdata.img
   fastboot boot n564-boot.img          # test from RAM first
   fastboot flash boot n564-boot.img    # make it permanent once it boots
   ```
3. Log in on the USB serial console (`screen /dev/tty.usbmodem* 115200`) as
   `debian` / `n564` and change the password. Give the tablet internet
   (e.g. macOS Internet Sharing to the "N564 Debian" USB interface), then
   **grow the filesystem before installing anything** (the image is only 2 GB;
   installing packages first fills it and leaves apt half-done):
   ```sh
   df -h /                          # ~2 GB before
   sudo resize2fs /dev/mmcblk0p30
   df -h /                          # ~12 GB after
   ```
   Set the clock (apt rejects Debian's signatures as "not live" if the RTC lost
   its time). On the Mac, `date -u +"%Y-%m-%d %H:%M:%S"`; on the tablet:
   ```sh
   sudo date -u -s "YYYY-MM-DD HH:MM:SS"
   ```
   Then `sudo n564-setup` installs everything (base tools, desktop, GPU and
   GPS firmware, gpsd) in one go, and `sudo n564-setup wifi SSID PASSWORD` sets
   up Wi-Fi. If apt reports unmet dependencies from an earlier attempt that ran
   out of space, run `sudo apt --fix-broken install` and then `n564-setup` again.
4. Wi-Fi: the first boot copies the firmware from the untouched stock
   partitions and assigns `wlan0` a stable MAC. Then:
   ```sh
   sudo sh -c 'wpa_passphrase "SSID" "password" > /etc/wpa_supplicant/wpa_supplicant-wlan0.conf'
   sudo systemctl enable --now wpa_supplicant@wlan0
   ```

Tablets installed earlier are brought up to date with
`tools/update/install-2026-12-11.sh`: copy it with the tools it installs (and
`exfat.ko`, `nls_utf8.ko`, `n564-lpass-clocks.ko` built for the running
kernel) into one folder on the tablet, run `sudo ./install.sh`, then flash boot
v23. It is safe to run again.

The Android `system`, `modem` and `persist` partitions are left intact (they
provide the Wi-Fi firmware), so Android can be restored by flashing the
backed-up `boot.img` and formatting `userdata`.

## Apps

- **Navigator** (offline topo map, GPS tracks, waypoints, trackback) lives in
  its own repository: [n564-nav](../n564-nav).
- **Car Dash** (OBD2 engine data, fault codes and a moving map, for a
  Bluetooth or Wi-Fi ELM327 adapter) lives in its own repository:
  [n564-obd](../n564-obd).
- `n564-launcher`: touch home screen with app tiles, open windows, sliders,
  weather (landscape) and a Settings page (radios, display, sound, low power
  mode, sleep, time zone, storage, about) with the Wi-Fi network list,
  Bluetooth pairing, an optional PIN screen lock, the battery levels and
  Debian software updates
- `n564-files` ("Files"): touch file manager: places, list or thumbnail
  grid, copy/move/rename, Trash, SD card eject, picture and text viewers
- `n564-camera`: camera app (live view, gallery, GPS EXIF); `n564-photo` on
  the command line
- `n564-wifi` and `n564-bluetooth` (backends of Settings › Wi-Fi and › Bluetooth), `n564-powerkey` (power key, sleep),
  `n564-volume`/`n564-osd` (volume keys and bar), `n564-autorotate`,
  `n564-renderer` (GPU or CPU drawing), `n564-gps-time` and `n564-rtc`
  (clock from GPS, kept across power-off), `n564-sleep` (suspend test),
  `n564-pygame-neon` (pygame drawing with NEON for all of the apps above),
  `n564-settings-helper parked` (Car Dash with the engine off: CPU capped, GPS paused)

See [`docs/debian-install.md`](docs/debian-install.md) for each.

## Kernel changes

- `qcom-msm8909-pm8916.dtsi`: regulator map for MSM8909 boards with a PM8916
- `qcom-msm8909-mitac-n564.dts`: the board (framebuffer, keys, touch, gauge,
  USB, SD, Wi-Fi with `qcom,wcn3660b`)
- `msg2638`: new `mstar,msg28xx` variant (10 fingers, 43-byte reports)
- `phy-qcom-usb-hs` / `ci_hdrc_msm`: `qcom,vbus-always-valid` /
  `qcom,vbus-always-active` for boards whose VBUS only reaches an external
  charger, so USB device mode works without cable detection
- camss: MSM8909 support with a new **VFE 3.2** backend (RDI raw path). The
  AXI halt is skipped at stream stop (issuing it cold-resets the SoC now and
  then), and gen1 output handling gains a scratch buffer because VFE 3.2 cannot
  drop frames (`no_framedrop`)
- `qcom-msm8909-camera.dtsi`: apps SMMU (context 3 must be the non-secure
  `-ns` variant) and the camss node; GCC gains a 19.2 MHz MCLK
- `ov8856`: exposes DT rotation/orientation, and keeps the Bayer order chosen
  by the active format (TRY/G_FMT/open no longer reset it, which made
  libcamera's stream start fail with EPIPE)
- The PM8916 RTC stays read-only: allowing the kernel to set it caused a
  reset loop (`n564-rtc` keeps a saved offset instead)
- `gcc-msm8909`: the ULTAUDIO/codec clocks (audio), and MDSS_GDSC always on,
  so the bootloader's display survives suspend
- `CONFIG_SUSPEND` (s2idle; boot v24+), kernel release
  `7.0.0-msm8916-sleep-…` so its modules sit beside the older ones

These are bring-up patches, not yet in upstreamable shape.

## License

GPL-2.0-only (see [LICENSE](LICENSE)), as the kernel patches and device trees
derive from Linux. `lk2nd/apq8009-mitac-n564.dts` is BSD-3-Clause like the rest
of lk2nd.
