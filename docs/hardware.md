# MiTAC N564 hardware and porting notes

## Identity
- MiTAC N564 = Mio "chiron" fleet tablet (MioWORK F740 family); the units tested were sold through a fleet-telematics provider
- Stock: Android 6.0.1 MMB29M, **userdebug** build (adb root works), kernel 3.10.49, SELinux permissive
- **Bootloader unlocked** out of the box (`fastboot oem device-info`: Device unlocked: true)
- SoC: APQ8009 (socinfo id 265) + **PM8916** PMIC — board "MSM8909-PM8916 QRD SKUT"
- RAM 2 GB, eMMC 16 GB, no modem (baseband=apq); **32-bit only** (no ARM64 in TrustZone)
- Stock boot.img appends 4 DTBs: #0–2 board-id `<0x2060b 10>` (different panel, Zinitix touch only), #3 `<0x2060b 11>` (kd070d57 + MStar touch); msm-id `<0xf5 0 0x102 0 0x109 0 0x113 0>`, pmic-id `<0x1000b 0 0 0>`
- **Stock aboot rejects appended DTBs that list more than one `qcom,board-id` pair ("dtb not found")**

## Partitions (mmcblk0)
p1 modem, p2 sbl1, p3 sbl1bak, p4 aboot, p5 abootbak, p6 rpm, p7 rpmbak, p8 tz, p9 tzbak, p10 pad, p11 modemst1, p12 modemst2, p13 misc, p14 fsc, p15 ssd, p16 splash, p17 DDR, p18 fsg, p19 sec, p20 **boot** (31 MiB), p21 **system** (1228 MiB), p22 persist, p23 cache, p24 recovery, p25 devinfo, p26 keystore, p27 oem, p28 config, p29 reserved, p30 **userdata** (12.5 GiB)

## Display
- Panel kd070d57, DSI video mode, native 600×1024 portrait (mounted landscape, `androidboot.lcd_angle=90`), 4 lanes, 24 bpp, burst, 60 Hz
- Bootloader splash: DMA_P @ 0x83200000, stride 1800, RGB888 (simplefb `r8g8b8`) — used as the display on mainline for now
- Porches HFP 80 / HBP 60 / HSW 1; VFP 35 / VBP 25 / VSW 1; PHY timings `5f 12 0a 00 32 34 10 16 0f 03 04 00`
- On: DCS-long `b0 5a`; `b1 03`; `0x11` (120 ms); `0x29` (50 ms). Off: `0x28` (50 ms); `0x10` (120 ms)
- GPIOs: lcd-pwr-en 22, lcd-vdd-en 65, backlight-en 82; vdd L17, vddio L5; backlight PM8916 MPP4 PWM

## Touch
- **MStar MSG28xx** at I²C **0x26** on blsp_i2c5 (78b9000). Stock dmesg calls it "ILITEK" and the stock DT lists `tchip,ilitek` @0x41, but the driver that binds is MStar's `msg2xxx`, which talks to 0x26. A Zinitix ZT7554 @0x20 is the alternate supplier (not present on the unit tested)
- Reports: mode byte 0x5A, 10 finger slots × 4 bytes, proximity, checksum = 43 bytes. Mainline `msg2638` reads 23 → checksum fails; patched with an `mstar,msg28xx` variant
- GPIOs: IRQ 13 (edge falling), reset 12 (active low), power enable 72 (C_TP_EN), vddio L6
- Raw range 0..2047 on both axes; in landscape use X runs left→right and Y is inverted
- Do not issue raw 43-byte `i2ctransfer` reads while the driver is bound: it stalls the bus (-110)

## Wi-Fi
- Pronto v3 + iris companion with a **48 MHz** crystal ("WCN v2.0 RadioPhy vIris_TSMC_4.0 with 48MHz XO"), dual band → use `qcom,wcn3660b`. The stock DT auto-detects the XO (`qcom,has-autodetect-xo`)
- With `qcom,wcn3620` (19.2 MHz) the firmware never completes cold boot, "Failed to push NV to chip", and a watchdog crashes it every ~60 s
- Firmware: `wcnss.mdt`/`.bNN` from the modem partition (`/image`), `WCNSS_qcom_wlan_nv.bin` from persist (factory calibrated) / system
- `wcn36xx` only reads a MAC from DT `local-mac-address`; otherwise it is all zeros. The Debian overlay assigns a stable locally-administered MAC

## Other hardware
- SMB358 charger @0x57 and BQ27541 gauge @0x55 on blsp_i2c4 (78b8000)
- Sensors (BMA2x2, AK09911, LTR553, RPR0521) on i2c1; NFC (PN544, NPC300) and a PCA9570 expander on i2c2; camera on i2c3
- Keys: power + vol-down (PM8916 PON/RESIN), vol-up GPIO 90
- USB VBUS is routed to the SMB358, not to PM8916 USB_IN or the PHY → no cable detection; USB device mode needs forced VBUS
- Stock GPIO names of interest: cradle_usb_en (2), cradle_det (25), dcin_pwr_det (50), usb_host_pwren (78), dc5v_pwr_en (93), charge LEDs red 75 / green 77, sub_batt_chgen 76, sdhci_power 70

## Debugging tips
- `fastboot boot <img>` runs a kernel from RAM without flashing
- The test initramfs (`test-initramfs/init`) shows a status page on screen and exposes a USB serial shell (ACM) + network (NCM, 172.16.42.1)
- From Debian, `systemctl reboot --reboot-argument=bootloader` reaches fastboot
