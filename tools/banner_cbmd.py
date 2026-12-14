#!/usr/bin/env python3
"""CBMD (3DS banner) inspection / repack helper — prep tooling for the
New 3DS Edition banner/jingle import (item 6). NOT for decrypting
anything: input is a plaintext banner.bin exported from the user's own
console (or our own bannertool-generated .bnr for testing).

What it does today (validated against a bannertool-generated .bnr):
  * dumps the CBMD header fields and chunk offsets (CGFX LZ11 stream
    at header_size, CWAV at the header-table offset field),
  * scans for chunk magics (CGFX/CWAV) and printable strings with
    offsets (material/mesh/texture names live as strings in CGFX),
  * extracts the CWAV chunk payload to a file,
  * re-emits a CBMD from parts using a literal-only LZ11 encoder
    (always-valid LZ11: 0x00 flag bytes + literal runs) so a rebuilt
    banner can be fed to makerom via -DMCPE_BANNER_FILE.

LZ11 *decompression* of CGFX is intentionally not guessed here: when
the real banner.bin arrives, derive the exact copy formats from
bannertool's bundled sources (same author lineage as the .bnr maker)
and validate against the stream-end oracle (consumed == chunk size,
output contains DATA/DICT) before trusting it. Extracted assets from
the user's banner must stay OUT of git.
"""
import re
import struct
import sys


def u32le(d, off):
    return struct.unpack_from("<I", d, off)[0]


def strings_at(d, minlen=6):
    for m in re.finditer(rb"[ -~]{%d,}" % minlen, d):
        yield m.start(), m.group().decode("ascii", "replace")


def find_all(d, tag):
    out = []
    i = 0
    while True:
        j = d.find(tag, i)
        if j < 0:
            return out
        out.append(j)
        i = j + 1


def lz11_encode_literal(data):
    """Literal-only LZ11 stream (valid encodings: flag byte 0x00 = 8 literals)."""
    out = bytearray()
    # header: 0x11, decompressed size as u24 LE (matches bannertool streams
    # observed in generated .bnr files: 11 <size24le> then flag bytes)
    size = len(data)
    out.append(0x11)
    out += (size & 0xFFFFFF).to_bytes(3, "little")
    for i in range(0, size, 8):
        out.append(0x00)
        out += data[i:i + 8]
    return bytes(out)


def inspect(path):
    d = open(path, "rb").read()
    print(f"file {path}: {len(d)} bytes")
    if d[:4] != b"CBMD":
        print("  !! not a CBMD (bad magic)")
        return d
    hdr_size = u32le(d, 0x08) if len(d) >= 0x0C else 0
    print(f"  magic CBMD, u32@0x04={u32le(d,4):#x} header_size@0x08={hdr_size:#x}")
    # Empirical (bannertool-generated .bnr): u32 at 0x84 = CWAV chunk offset.
    if len(d) >= 0x88:
        print(f"  u32@0x84 (CWAV offset?) = {u32le(d,0x84):#x}")
    for tag in (b"CGFX", b"CWAV"):
        offs = find_all(d, tag)
        print(f"  {tag.decode()} at {[hex(o) for o in offs]}")
    cgfx = find_all(d, b"CGFX")
    cwav = find_all(d, b"CWAV")
    if cgfx and hdr_size:
        start = hdr_size
        end = cwav[0] if cwav else len(d)
        print(f"  CGFX LZ11 stream: {start:#x}..{end:#x} ({end-start} bytes), "
              f"first bytes {d[start:start+8].hex()}")
        if d[start] == 0x11 and len(d) >= start + 4:
            dec = int.from_bytes(d[start + 1:start + 4], "little")
            print(f"  LZ11 declared decompressed size (u24le @+1): {dec}")
    if cwav:
        off = cwav[0]
        print(f"  CWAV chunk at {off:#x}, header bytes {d[off:off+32].hex(' ')}")
    print("  strings (first 40, len>=8):")
    n = 0
    for off, s in strings_at(d, 8):
        print(f"    {off:#06x} {s[:72]}")
        n += 1
        if n >= 40:
            break
    return d


def extract_cwav(path, out_path):
    d = open(path, "rb").read()
    cwav = find_all(d, b"CWAV")
    if not cwav:
        print("no CWAV chunk found")
        return False
    off = cwav[0]
    # bannertool .bnr: CWAV is stored raw from its magic to EOF when last.
    open(out_path, "wb").write(d[off:])
    print(f"CWAV payload {len(d)-off} bytes -> {out_path}")
    return True


def rebuild(orig_path, new_cgfx_raw, out_path):
    """Rebuild CBMD keeping the original header/CWAV, replacing CGFX with
    literal-only LZ11 of new_cgfx_raw. Header CWAV offset is patched."""
    d = open(orig_path, "rb").read()
    hdr_size = u32le(d, 0x08)
    cwav_off = u32le(d, 0x84)
    head = bytearray(d[:hdr_size])
    tail = d[cwav_off:]
    comp = lz11_encode_literal(new_cgfx_raw)
    struct.pack_into("<I", head, 0x84, hdr_size + len(comp))
    open(out_path, "wb").write(bytes(head) + comp + tail)
    print(f"rebuilt {out_path}: header {hdr_size} + cgfx-lz11 {len(comp)} + cwav {len(tail)}")


if __name__ == "__main__":
    if len(sys.argv) < 2:
        print(__doc__)
        sys.exit(2)
    cmd = sys.argv[1]
    if cmd == "inspect":
        inspect(sys.argv[2])
    elif cmd == "extract-cwav":
        extract_cwav(sys.argv[2], sys.argv[3])
    elif cmd == "rebuild":
        # rebuild <orig.bnr> <cgfx-raw.bin> <out.bnr>
        rebuild(sys.argv[2], open(sys.argv[3], "rb").read(), sys.argv[4])
    else:
        print(f"unknown command {cmd}")
        sys.exit(2)
