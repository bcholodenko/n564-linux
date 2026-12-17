#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Build an Android boot image (header v0) for the MiTAC N564 stock bootloader.

The stock aboot needs the DTB appended to the zImage and the DTB must carry
qcom,msm-id / qcom,board-id / qcom,pmic-id matching the stock firmware, with
exactly ONE board-id pair (more than one makes aboot fail with "dtb not found").

usage: mkbootimg.py ZIMAGE DTB OUT [--initramfs FILE] [--cmdline STR]
"""
import argparse, gzip, hashlib, struct

ap = argparse.ArgumentParser()
ap.add_argument('zimage'); ap.add_argument('dtb'); ap.add_argument('out')
ap.add_argument('--initramfs', help='cpio(.gz); default: empty initramfs')
ap.add_argument('--cmdline', default='root=/dev/mmcblk0p30 rootfstype=ext4 rootwait rw '
                'console=tty0 fbcon=rotate:1 quiet loglevel=1 systemd.show_status=false '
                'udev.log_level=3 logo.nologo vt.global_cursor_default=0')
a = ap.parse_args()

kernel = open(a.zimage, 'rb').read() + open(a.dtb, 'rb').read()
if a.initramfs:
    ramdisk = open(a.initramfs, 'rb').read()
else:  # newc archive holding only the trailer (an empty initramfs)
    # fields: ino mode uid gid nlink mtime filesize devmajor devminor rdevmajor
    # rdevminor namesize check. (Before boot v28 filesize was 1 instead of nlink,
    # so the kernel printed "Initramfs unpacking failed" at emergency level.)
    name = b'TRAILER!!!\0'
    fields = [0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, len(name), 0]
    tr = b'070701' + b''.join(b'%08X' % v for v in fields) + name
    tr += b'\0' * ((-len(tr)) % 4)
    ramdisk = gzip.compress(tr + b'\0' * ((-len(tr)) % 512), mtime=0)

page, base = 2048, 0x80000000
sha = hashlib.sha1()
for blob in (kernel, ramdisk, b''):
    sha.update(blob); sha.update(struct.pack('<I', len(blob)))
hdr = struct.pack('<8s10I16s512s32s1024s', b'ANDROID!',
                  len(kernel), base + 0x8000, len(ramdisk), base + 0x2000000,
                  0, base + 0xf00000, base + 0x1e00000, page, 0, 0,
                  b'n564', a.cmdline.encode(), sha.digest(), b'')
pad = lambda b: b + b'\0' * ((-len(b)) % page)
open(a.out, 'wb').write(pad(hdr) + pad(kernel) + pad(ramdisk))
print(f'wrote {a.out}')
