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
| Bootloader | Stock Qualcomm aboot, **unlocked from the factory** on the units tested |

Full notes: [`docs/hardware.md`](docs/hardware.md). Debian install details and
pitfalls: [`docs/debian-install.md`](docs/debian-install.md).

## Status

| Feature | Status |
|---|---|
| Boot via stock aboot (`fastboot boot`/`flash boot`) | ✅ no lk2nd required |
| Display | ✅ simple-framebuffer left on by the bootloader (no GPU acceleration yet) |
| Touchscreen | ✅ MStar MSG28xx (patched `msg2638` driver) |
| Buttons (power, vol±) | ✅ |
| eMMC | ✅ |
| Battery gauge | ✅ BQ27541 |
| USB device mode (serial console + network) | ✅ (VBUS-forcing patches, see below) |
| Wi-Fi | ✅ 2.4 + 5 GHz (`wcn36xx`, firmware copied from the stock partitions) |
| Charging | ⚠️ hardware charges on its own defaults; SMB358 driver not enabled yet |
| DSI panel driver / GPU (Adreno 304) | ❌ todo |
| Audio, sensors, NFC, camera, Bluetooth | ❌ untested |

## Repository layout

```
kernel/patches/   patch against msm8916-mainline/linux @ ea3a5c52f
kernel/dts/       qcom-msm8909-pm8916.dtsi, qcom-msm8909-mitac-n564.dts
kernel/config-*   full kernel .config used for the Debian install
lk2nd/            optional lk2nd device entry (not needed with stock aboot)
debian/           image build script, overlay (USB gadget, firstboot, networkd)
tools/            mkbootimg.py (stock-aboot compatible), tsprobe.c (bring-up helper)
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
   (e.g. macOS Internet Sharing to the "N564 Debian" USB interface), then:
   ```sh
   sudo apt update
   sudo apt install kmod e2fsprogs openssh-server wpasupplicant iw systemd-timesyncd util-linux-extra
   sudo resize2fs /dev/mmcblk0p30
   ```
   If apt complains about signatures being "not live", the RTC lost its time:
   set it with `sudo date -u -s "YYYY-MM-DD HH:MM:SS"`.
4. Wi-Fi: the first boot copies the firmware from the untouched stock
   partitions and assigns `wlan0` a stable MAC. Then:
   ```sh
   sudo sh -c 'wpa_passphrase "SSID" "password" > /etc/wpa_supplicant/wpa_supplicant-wlan0.conf'
   sudo systemctl enable --now wpa_supplicant@wlan0
   ```

The Android `system`, `modem` and `persist` partitions are left intact (they
provide the Wi-Fi firmware), so Android can be restored by flashing the
backed-up `boot.img` and formatting `userdata`.

## Kernel changes

- `qcom-msm8909-pm8916.dtsi`: regulator map for MSM8909 boards with a PM8916
- `qcom-msm8909-mitac-n564.dts`: the board (framebuffer, keys, touch, gauge,
  USB, SD, Wi-Fi with `qcom,wcn3660b`)
- `msg2638`: new `mstar,msg28xx` variant (10 fingers, 43-byte reports)
- `phy-qcom-usb-hs` / `ci_hdrc_msm`: `qcom,vbus-always-valid` /
  `qcom,vbus-always-active` for boards whose VBUS only reaches an external
  charger, so USB device mode works without cable detection

These are bring-up patches, not yet in upstreamable shape.

## License

GPL-2.0-only (see [LICENSE](LICENSE)), as the kernel patches and device trees
derive from Linux. `lk2nd/apq8009-mitac-n564.dts` is BSD-3-Clause like the rest
of lk2nd.
