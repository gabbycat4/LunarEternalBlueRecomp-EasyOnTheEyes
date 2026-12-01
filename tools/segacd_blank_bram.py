#!/usr/bin/env python3
"""Write an empty, BIOS-formatted 8 KB Sega CD internal backup RAM (any game).
Layout = what the BIOS writes when it formats: $FF fill, then the 64-byte footer
"___________" + 0x40 + free blocks 0x007D (x4) + file count 0 (x4) + "SEGA_CD_ROM" + "RAM_CARTRIDGE___".
SHA-256 4390aad972163d9bbc8a8cd7d32e86b216e5a17a0d795c7d230942155e6a895b (same seed
SonicCDRecomp's packager accepts). usage: segacd_blank_bram.py OUT.brm"""
import hashlib, sys

EMPTY_SHA256 = "4390aad972163d9bbc8a8cd7d32e86b216e5a17a0d795c7d230942155e6a895b"


def blank() -> bytes:
    footer = (b"_" * 11 + bytes([0, 0, 0, 0, 0x40]) + (0x7D).to_bytes(2, "big") * 4 + bytes(8)
              + b"SEGA_CD_ROM\x00\x01\x00\x00\x00" + b"RAM_CARTRIDGE___")
    data = b"\xff" * (8192 - len(footer)) + footer
    assert hashlib.sha256(data).hexdigest() == EMPTY_SHA256
    return data


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    with open(sys.argv[1], "xb") as f:
        f.write(blank())
