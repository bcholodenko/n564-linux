#!/bin/sh
# N564 update (2026-12-11): boot logo, auto-rotation, Wi-Fi picker, Bluetooth,
# audio, the USB-console fix, microSD with exFAT and a file manager, desktop
# sound through PipeWire, the n564-launcher home screen, the Camera app and
# the clock set from GPS and kept across power-off, the Settings page and low
# power mode, the power key, sleep (boot v24) and the volume keys (audio and microSD
# need boot v23). Safe to run again: every step
# overwrites or checks first.
#   sudo ./install.sh        then flash n564-debian-boot-v23.img and reboot
set -e
[ "$(id -u)" = 0 ] || { echo "run with sudo"; exit 1; }
cd "$(dirname "$0")"
U=${SUDO_USER:-debian}
H=$(getent passwd "$U" | cut -d: -f6)

echo "== packages"
apt-get install -y --no-install-recommends bluez alsa-utils python3-pil python3-numpy \
	python3-pygame fonts-dejavu-core >/dev/null
apt-get install -y --no-install-recommends exfatprogs pcmanfm udisks2 udiskie gvfs swaybg wob >/dev/null
apt-get install -y --no-install-recommends pipewire pipewire-pulse pipewire-alsa wireplumber \
	alsa-ucm-conf >/dev/null

echo "== tools"
install -m 755 n564-splash n564-bt-addr /usr/local/sbin/
install -m 755 n564-autorotate n564-wifi n564-audio-test n564-audio-steps n564-launcher \
	n564-camera n564-idle n564-screen n564-powerkey n564-volume n564-osd n564-session \
	n564-renderer /usr/local/bin/
install -m 755 n564-desktop-config n564-gps-time n564-camera-setup n564-rtc \
	n564-settings-helper n564-sleep /usr/local/sbin/
# tools you run yourself, also on the normal PATH (sbin is not on it)
ln -sf /usr/local/sbin/n564-sleep /usr/local/bin/n564-sleep
ln -sf /usr/local/sbin/n564-rtc /usr/local/bin/n564-rtc

echo "== artwork: Camera icon, desktop wallpaper (no grey flash between screens)"
install -D -m 644 n564-camera.png /usr/local/share/icons/hicolor/256x256/apps/n564-camera.png
install -D -m 644 n564-wallpaper.png /usr/local/share/n564/wallpaper.png
install -D -m 644 wob.ini /usr/local/share/n564/wob.ini

echo "== power key: the desktop handles it (screen off/on, hold for the menu), not logind"
install -D -m 644 n564-power.conf /etc/systemd/logind.conf.d/n564-power.conf
systemctl kill -s HUP systemd-logind 2>/dev/null || true

echo "== boot logo (MiTAC bootloader: reserved:/Pic/UT/utlogo_[hv].bmp)"
n564-splash utlogo

echo "== USB serial console without the console lock (sway start race)"
install -d /etc/systemd/system/serial-getty@ttyGS0.service.d
rm -f /etc/systemd/system/serial-getty@ttyGS0.service.d/after-tty1.conf
printf '[Service]\nStandardInput=null\nStandardOutput=journal\nTTYReset=no\nTTYVHangup=no\nTTYVTDisallocate=no\nUtmpIdentifier=\n' > /etc/systemd/system/serial-getty@ttyGS0.service.d/no-console-lock.conf

echo "== clock from GPS when gpsd has a fix (n564-gps-time)"
install -m 644 n564-gps-time.service /etc/systemd/system/
systemctl daemon-reload
systemctl enable n564-gps-time.service >/dev/null 2>&1
systemctl restart n564-gps-time.service || true

echo "== clock kept across power-off: PMIC RTC + saved offset (n564-rtc)"
install -m 644 n564-rtc.service n564-rtc-save.service n564-rtc-save.timer /etc/systemd/system/
systemctl daemon-reload
systemctl enable n564-rtc.service n564-rtc-save.timer >/dev/null 2>&1
systemctl start n564-rtc-save.timer || true
n564-rtc save || true

echo "== Settings page: root helper without a password, low power mode at boot"
install -m 440 n564-settings.sudoers /etc/sudoers.d/n564-settings.tmp
if visudo -cf /etc/sudoers.d/n564-settings.tmp >/dev/null; then
	mv /etc/sudoers.d/n564-settings.tmp /etc/sudoers.d/n564-settings
else
	rm -f /etc/sudoers.d/n564-settings.tmp
	echo "   sudoers rule rejected; Settings cannot change radios or the time zone"
fi
install -m 644 n564-lowpower.service /etc/systemd/system/
systemctl daemon-reload
systemctl enable n564-lowpower.service >/dev/null 2>&1

echo "== Camera app (packages, menu entry; replaces Take Photo)"
n564-camera-setup >/dev/null 2>&1 || echo "   camera setup did not finish (no internet?): run  sudo n564-camera-setup  later"

echo "== Bluetooth address from persist (unique per tablet)"
install -m 644 n564-bt-addr.service /etc/systemd/system/
systemctl daemon-reload
systemctl enable n564-bt-addr.service >/dev/null 2>&1

echo "== audio: LPASS clock module (kernel #15 / boot v22), no ALSA restore at boot"
KV=$(uname -r)
install -D -m 644 n564-lpass-clocks.ko "/lib/modules/$KV/extra/n564-lpass-clocks.ko"
depmod "$KV"
ln -sf /dev/null /etc/systemd/system/alsa-restore.service
ln -sf /dev/null /etc/systemd/system/alsa-state.service
rm -f /etc/modprobe.d/n564-audio-test.conf

echo "== desktop sound: N564 UCM profile for PipeWire (speaker, headphones, mic)"
install -D -m 644 ucm/N564.conf /usr/share/alsa/ucm2/conf.d/N564/N564.conf
install -D -m 644 ucm/HiFi.conf /usr/share/alsa/ucm2/MiTAC/N564/HiFi.conf
systemctl --global enable pipewire.socket pipewire-pulse.socket wireplumber.service >/dev/null 2>&1 || true
usermod -aG audio "$U"

echo "== display: n564-mdp3-drm (no per-frame copy, flips on the frame interrupt)"
# built for the kernel of boot v24/v25; loaded at boot before the desktop starts
SKV=7.0.0-msm8916-sleep-gea3a5c52f8f6-dirty
if [ -d "/lib/modules/$SKV" ]; then
	install -D -m 644 n564-mdp3-drm.ko "/lib/modules/$SKV/extra/n564-mdp3-drm.ko"
	depmod "$SKV"
	install -D -m 644 n564-display.conf /etc/modules-load.d/n564-display.conf
	install -D -m 644 n564-display-options.conf /etc/modprobe.d/n564-display.conf
else
	echo "   needs the v11 modules (boot v24/v25 kernel): skipped"
fi

echo "== microSD: exFAT and UTF-8 names (cards formatted on a Mac or PC)"
if ! modinfo exfat >/dev/null 2>&1; then
	install -D -m 644 exfat.ko "/lib/modules/$KV/extra/exfat.ko"
	install -D -m 644 nls_utf8.ko "/lib/modules/$KV/extra/nls_utf8.ko"
fi
depmod "$KV"

echo "== desktop: Wi-Fi picker, rotation, SD card auto-mount"
if [ -f "$H/.config/sway/config" ] && ! grep -q 'exec udiskie' "$H/.config/sway/config"; then
	printf '%s\n' '# mount SD cards and USB drives when inserted (/media/USER/LABEL)' 'exec udiskie' >> "$H/.config/sway/config"
fi
if [ -f "$H/.config/waybar/config" ] && ! grep -q n564-wifi "$H/.config/waybar/config"; then
	sed -i 's|"format-disconnected": "no Wi-Fi", "tooltip": false }|"format-disconnected": "no Wi-Fi", "tooltip": false, "on-click": "pkill -f n564-wifi \|\| n564-wifi" }|' "$H/.config/waybar/config"
fi
if [ -f "$H/.config/sway/config" ] && ! grep -q n564-autorotate "$H/.config/sway/config"; then
	printf '%s\n' '# turn the screen with the tablet' 'exec n564-autorotate' >> "$H/.config/sway/config"
fi
echo "== the terminal is called Terminal in the app list (not Foot)"
install -d /usr/local/share/applications
for f in /usr/share/applications/org.codeberg.dnkl.foot.desktop /usr/share/applications/foot.desktop; do
	if [ -e "$f" ]; then sed -e 's/^Name=Foot$/Name=Terminal/' "$f" > "/usr/local/share/applications/${f##*/}"; fi
done

echo "== sway started by n564-session (renderer from n564-renderer, CPU unless chosen)"
if [ -f "$H/.bash_profile" ] && ! grep -q 'exec n564-session' "$H/.bash_profile"; then
	sed -i -e '/export WLR_RENDERER=/d' -e '/^ *# CPU drawing: the GPU path/d' \
		-e 's|exec sway > /tmp/sway.log 2>&1|exec n564-session|' "$H/.bash_profile"
fi

echo "== home screen: n564-launcher at login, Apps button, volume in the top bar"
/usr/local/sbin/n564-desktop-config "$H"
install -d /usr/local/share/applications
cat > /usr/local/share/applications/n564-wifi.desktop <<'D'
[Desktop Entry]
Type=Application
Name=Wi-Fi
Exec=n564-wifi
Icon=network-wireless
Terminal=false
D
cat > /usr/local/share/applications/n564-rotation-lock.desktop <<'D'
[Desktop Entry]
Type=Application
Name=Rotation Lock
Exec=sh -c 'n564-autorotate toggle'
Icon=object-rotate-right
Terminal=false
D

if ! grep -q '^ctrl_interface=' /etc/wpa_supplicant/wpa_supplicant-wlan0.conf 2>/dev/null; then
	echo "== Wi-Fi control for the desktop (Wi-Fi drops for a few seconds)"
	n564-wifi --setup >/dev/null 2>&1 || true
fi

systemctl daemon-reload

echo
if grep -q freeze /sys/power/state 2>/dev/null; then
	echo "Done. Boot v24 or later is already running (v25 keeps the display alive"
	echo "through sleep: flash it if you have v24). Reboot to start everything:"
	echo "  sudo reboot"
else
	echo "Done. Now install the v24 kernel modules and flash boot v24 (sleep support):"
	echo "  sudo tar xzf n564-modules-v11.tar.gz -C /usr/lib/modules && sudo depmod 7.0.0-msm8916-sleep-gea3a5c52f8f6-dirty"
	echo "  sudo systemctl reboot --reboot-argument=bootloader"
	echo "  (Mac) fastboot flash boot n564-debian-boot-v25.img && fastboot reboot"
	echo "Check afterwards: n564-sleep status   (sleep states: freeze mem)"
fi
