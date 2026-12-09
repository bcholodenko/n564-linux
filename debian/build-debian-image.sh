#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Build a flashable Debian 13 armhf userdata image for the MiTAC N564.
# Usage: build-debian-image.sh rootfs.tar.xz
set -euo pipefail
TAR=$1; OUT=~/n564/out; IMG=$OUT/n564-debian-raw.img; MNT=/mnt/n564root
mkdir -p $OUT $MNT
rm -f $IMG; truncate -s 2000M $IMG
mkfs.ext4 -q -F -L n564root -O ^metadata_csum_seed $IMG
mount -o loop $IMG $MNT
trap 'umount -R $MNT 2>/dev/null || true' EXIT
# Extract inside the image with a confined ARM busybox, so the archive's
# absolute symlinks resolve within the image and never on the build host.
cp "${BUSYBOX:-/tmp/rd/bin/busybox}" $MNT/busybox.n564; cp "$TAR" $MNT/.rootfs.tar.xz
chroot $MNT /busybox.n564 sh -c '/busybox.n564 xz -dc /.rootfs.tar.xz | /busybox.n564 tar -x -f - -C /'
rm -f $MNT/busybox.n564 $MNT/.rootfs.tar.xz
# refuse to continue if anything we are about to write on the host side is a symlink
for p in etc etc/modules-load.d etc/systemd etc/systemd/system etc/systemd/network usr/local/sbin etc/hostname etc/hosts etc/fstab; do
  [ -L "$MNT/$p" ] && { echo "unexpected symlink: $p"; exit 1; }
done
mkdir -p $MNT/usr/lib/modules && cp -a "${MODULES:-$HOME/n564/modules}/lib/modules/." $MNT/usr/lib/modules/
cp -a "$(dirname "$0")/overlay/." $MNT/
echo n564 > $MNT/etc/hostname
printf '127.0.0.1\tlocalhost\n127.0.1.1\tn564\n' > $MNT/etc/hosts
printf '/dev/mmcblk0p30\t/\text4\tdefaults,noatime\t0\t1\n' > $MNT/etc/fstab
rm -f $MNT/etc/resolv.conf; ln -s /run/systemd/resolve/resolv.conf $MNT/etc/resolv.conf 2>/dev/null || true
for d in proc sys dev; do mount --bind /$d $MNT/$d; done
chroot $MNT /bin/sh -e <<'C'
export DEBIAN_FRONTEND=noninteractive LANG=C
echo "root:n564" | chpasswd
id debian >/dev/null 2>&1 || useradd -m -s /bin/bash debian
for g in sudo video input audio render plugdev netdev; do getent group $g >/dev/null && usermod -aG $g debian || true; done
echo "debian:n564" | chpasswd
systemctl enable n564-usb-gadget.service n564-firstboot.service serial-getty@ttyGS0.service systemd-networkd.service
systemctl enable systemd-resolved.service 2>/dev/null || true
systemctl enable getty@tty1.service 2>/dev/null || true
# container images mask some units that matter on real hardware
for u in systemd-udevd.service systemd-udev-trigger.service systemd-modules-load.service getty@tty1.service; do systemctl unmask $u 2>/dev/null || true; done
echo "== packages of note"; dpkg -l | awk '/^ii/{print $2}' | grep -E '^(e2fsprogs|systemd|udev|kmod|apt|sudo|openssh-server|wpasupplicant|iw|systemd-resolved|ifupdown|netplan)' | tr '\n' ' '; echo
C
rm -f $MNT/etc/systemd/system/*/systemd-networkd-wait-online.service; ln -sf /dev/null $MNT/etc/systemd/system/systemd-networkd-wait-online.service
for d in dev sys proc; do umount $MNT/$d; done
KV=$(ls "${MODULES:-$HOME/n564/modules}/lib/modules" | head -1)
depmod -b $MNT/usr -a "$KV" 2>/dev/null || depmod -b $MNT -a "$KV"
ls $MNT/usr/lib/modules/$KV/modules.dep
# static busybox as a fallback modprobe until kmod is installed from apt
install -m 755 "${BUSYBOX:-/tmp/rd/bin/busybox}" $MNT/usr/local/bin/busybox
du -sh $MNT; df -h $MNT | tail -1
umount $MNT; trap - EXIT
e2fsck -fy $IMG >/dev/null || true
python3 "$(dirname "$0")/raw2simg_basic.py" $IMG $OUT/n564-debian-userdata.img
ls -l $OUT
