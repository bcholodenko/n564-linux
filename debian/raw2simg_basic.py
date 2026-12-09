#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Raw ext4 image -> Android sparse image using only RAW and DONT_CARE chunks
(no FILL/CRC), for old bootloaders. All-zero blocks become DONT_CARE."""
import struct, sys
src, dst = sys.argv[1], sys.argv[2]
BS = 4096
data = open(src, 'rb')
size = data.seek(0, 2); data.seek(0)
assert size % BS == 0
nblocks = size // BS
zero = bytes(BS)
chunks = []  # (type, nblocks, payload_offset_list or None)
cur_type = None; run = []
def flush():
    global run, cur_type
    if run: chunks.append((cur_type, run)); run = []
i = 0
while i < nblocks:
    b = data.read(BS)
    t = 0xCAC3 if b == zero else 0xCAC1
    if t != cur_type or (t == 0xCAC1 and len(run) >= 4096):  # cap RAW chunks at 16 MiB
        flush(); cur_type = t
    run.append(i)
    i += 1
flush()
out = open(dst, 'wb')
out.write(struct.pack('<IHHHHIIII', 0xED26FF3A, 1, 0, 28, 12, BS, nblocks, len(chunks), 0))
for t, blocks in chunks:
    n = len(blocks)
    if t == 0xCAC1:
        out.write(struct.pack('<HHII', t, 0, n, 12 + n * BS))
        data.seek(blocks[0] * BS); out.write(data.read(n * BS))
    else:
        out.write(struct.pack('<HHII', t, 0, n, 12))
out.close()
raw = sum(len(b) for t, b in chunks if t == 0xCAC1)
print(f"chunks={len(chunks)} raw_blocks={raw} ({raw*BS/1e6:.0f} MB) of {nblocks}")
