"""Converts an X window dump (xwd, 24/32-bit ZPixmap) to PNG, with no libraries.
   python3 xwd2png.py in.xwd out.png [crop: x y w h]"""
import struct, sys, zlib


def main():
    data = open(sys.argv[1], "rb").read()
    hdr = struct.unpack(">25I", data[:100])
    header_size, _, fmt, depth, w, h = hdr[0], hdr[1], hdr[2], hdr[3], hdr[4], hdr[5]
    byte_order, bpp, bpl, ncolors = hdr[7], hdr[11], hdr[12], hdr[19]
    rmask, gmask, bmask = hdr[13], hdr[14], hdr[15]
    if fmt != 2 or bpp not in (24, 32):
        sys.exit(f"unsupported xwd: format {fmt}, {bpp} bits per pixel")
    off = header_size + ncolors * 12
    x0, y0, cw, ch = 0, 0, w, h
    if len(sys.argv) >= 7:
        x0, y0, cw, ch = map(int, sys.argv[3:7])

    def shift(mask):
        s = 0
        while mask and not mask & 1:
            mask >>= 1
            s += 1
        return s

    rs, gs, bs = shift(rmask), shift(gmask), shift(bmask)
    step = bpp // 8
    rows = []
    for y in range(y0, y0 + ch):
        row = bytearray(b"\0")
        base = off + y * bpl
        for x in range(x0, x0 + cw):
            p = data[base + x * step: base + x * step + step]
            v = int.from_bytes(p, "little" if byte_order == 0 else "big")
            row += bytes(((v & rmask) >> rs, (v & gmask) >> gs, (v & bmask) >> bs))
        rows.append(bytes(row))

    def chunk(t, b):
        c = t + b
        return struct.pack(">I", len(b)) + c + struct.pack(">I", zlib.crc32(c) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", cw, ch, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(b"".join(rows), 9)) + chunk(b"IEND", b"")
    open(sys.argv[2], "wb").write(png)


main()
