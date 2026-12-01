#!/usr/bin/env python3
"""Extract Lunar: Eternal Blue (USA) ISO9660 files from the raw data track (MODE1/2352). The single-file
.bin works too: track 1 is its first 199,641 sectors and the ISO only points inside it.
Owned-input tool: output stays local (work/), never commit it.
usage: lunar_extract.py TRACK01.bin OUTDIR [--all]   (default skips the 379 MB of .PCM voice/music streams)
Also writes IP.bin / SP.bin from the boot header and a manifest.tsv."""
import struct, sys, os, hashlib
src, out = sys.argv[1], sys.argv[2]
take_all = "--all" in sys.argv
f = open(src, "rb")
def sec(n): f.seek(n*2352+16); return f.read(2048)
def rd(lba, size): return b"".join(sec(lba+i) for i in range((size+2047)//2048))[:size]
os.makedirs(out, exist_ok=True)
h = sec(0)
ip_off, ip_sz, sp_off, sp_sz = struct.unpack(">IIII", h[0x30:0x38]+h[0x40:0x48])
sysarea = rd(0, 0x8000)
open(os.path.join(out, "IP.bin"), "wb").write(sysarea[ip_off:ip_off+ip_sz])
open(os.path.join(out, "SP.bin"), "wb").write(sysarea[sp_off:sp_off+sp_sz])
p = sec(16); root = p[156:190]
lba, size = struct.unpack("<I", root[2:6])[0], struct.unpack("<I", root[10:14])[0]
data = rd(lba, size); i = 0; man = []
while i < len(data):
    l = data[i]
    if l == 0: i = (i//2048+1)*2048; continue
    r = data[i:i+l]; n = r[33:33+r[32]].decode()
    if n not in ("\x00", "\x01"):
        n = n.split(";")[0]; el, es = struct.unpack("<I", r[2:6])[0], struct.unpack("<I", r[10:14])[0]
        if take_all or not n.endswith(".PCM"):
            b = rd(el, es); open(os.path.join(out, n), "wb").write(b)
            man.append(f"{n}\t{el}\t{es}\t{hashlib.sha256(b).hexdigest()}")
    i += l
open(os.path.join(out, "manifest.tsv"), "w").write("name\tlba\tsize\tsha256\n" + "\n".join(man) + "\n")
print(len(man), "files ->", out)
