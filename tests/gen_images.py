#!/usr/bin/env python3
"""gen_images.py OUTDIR - test images for test_image, and what each must
decode to.

Writes OUTDIR/NAME.{gif,png,jpg,webp}, OUTDIR/NAME.rgba (the expected pixels,
R G B A for every pixel of the canvas) and prints a manifest on stdout,
one image a line:

    NAME FILE W H SHIFT TOLERANCE EXPECT

TOLERANCE is the largest difference allowed in any channel of a pixel
(0: exact), EXPECT is "ok" or an error the decoder must give
("unsupported"). PNGs come from a small encoder here, which can do what
Pillow can't (2/4/16-bit, Adam7, every filter type); GIFs, JPEGs and WebPs from
Pillow, whose libjpeg and libwebp decode the reference pixels.

Needs Pillow; with none, prints nothing (test_image then has nothing to
test, and says so)."""
import os, struct, sys, zlib

try:
    from PIL import Image
except ImportError:
    sys.exit(0)

OUT = sys.argv[1]
os.makedirs(OUT, exist_ok=True)
lines = []


def pattern(w, h, seed=0):
    """an RGBA picture with edges, gradients and some transparency"""
    px = []
    for y in range(h):
        for x in range(w):
            r = (x * 255 // max(1, w - 1) + seed) & 255
            g = (y * 255 // max(1, h - 1)) & 255
            b = ((x ^ y) * 9 + seed * 7) & 255
            a = 255 if (x + y) % 7 else 0
            px.append((r, g, b, a))
    return px


def rgba_bytes(px):
    return bytes(c for p in px for c in p)


def emit(name, ext, data, w, h, ref, shift=0, tol=0, expect="ok"):
    with open(os.path.join(OUT, name + "." + ext), "wb") as f:
        f.write(data)
    with open(os.path.join(OUT, name + ".rgba"), "wb") as f:
        f.write(ref)
    lines.append("%s %s.%s %d %d %d %d %s" % (name, name, ext, w, h, shift, tol, expect))


# --- PNG, by hand -------------------------------------------------------------

def chunk(t, d):
    return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)


def filt(kind, line, prev, bpp):
    out = bytearray()
    for i, x in enumerate(line):
        a = line[i - bpp] if i >= bpp else 0
        b = prev[i]
        c = prev[i - bpp] if i >= bpp else 0
        if kind == 0:
            p = 0
        elif kind == 1:
            p = a
        elif kind == 2:
            p = b
        elif kind == 3:
            p = (a + b) // 2
        else:
            pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
            p = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
        out.append((x - p) & 255)
    return bytes([kind]) + bytes(out)


def pack_row(samples, depth):
    if depth == 8:
        return bytes(samples)
    if depth == 16:
        return b"".join(struct.pack(">H", s) for s in samples)
    out, acc, n = bytearray(), 0, 0
    for s in samples:
        acc = (acc << depth) | s
        n += depth
        if n == 8:
            out.append(acc)
            acc, n = 0, 0
    if n:
        out.append(acc << (8 - n))
    return bytes(out)


A7 = [(0, 0, 8, 8), (4, 0, 8, 8), (0, 4, 4, 8), (2, 0, 4, 4), (0, 2, 2, 4), (1, 0, 2, 2), (0, 1, 1, 2)]


def png(w, h, ctype, depth, pixels, plte=None, trns=None, interlace=False):
    """pixels: rows of sample tuples, at the image's depth"""
    chans = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ctype]
    bpp = max(1, chans * depth // 8)
    raw, k = bytearray(), 0
    passes = A7 if interlace else [(0, 0, 1, 1)]
    for x0, y0, dx, dy in passes:
        pw = (w - x0 + dx - 1) // dx if w > x0 else 0
        ph = (h - y0 + dy - 1) // dy if h > y0 else 0
        if pw == 0 or ph == 0:
            continue
        prev = bytes(len(pack_row([0] * (pw * chans), depth)))
        for j in range(ph):
            y = y0 + j * dy
            samples = []
            for i in range(pw):
                samples.extend(pixels[y][x0 + i * dx])
            line = pack_row(samples, depth)
            raw += filt(k % 5, line, prev, bpp)
            k += 1
            prev = line
    ihdr = struct.pack(">IIBBBBB", w, h, depth, ctype, 0, 0, 1 if interlace else 0)
    data = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr)
    if plte:
        data += chunk(b"PLTE", plte)
    if trns is not None:
        data += chunk(b"tRNS", trns)
    z = zlib.compress(bytes(raw), 9)
    # IDAT in several chunks, as encoders send big images
    for i in range(0, len(z), 97):
        data += chunk(b"IDAT", z[i:i + 97])
    return data + chunk(b"IEND", b"")


def to8(v, depth):
    return {1: 255, 2: 85, 4: 17, 8: 1}[depth] * v if depth <= 8 else v >> 8


def png_case(name, w, h, ctype, depth, interlace=False):
    src = pattern(w, h, depth + ctype)
    mx = (1 << depth) - 1
    rows, ref = [], []
    plte = trns = None
    if ctype == 3:
        n = 1 << depth
        pal = [((i * 53) & 255, (i * 101) & 255, (i * 197) & 255) for i in range(n)]
        alphas = [255 if i % 3 else 128 for i in range(n)]
        plte = bytes(c for p in pal for c in p)
        trns = bytes(alphas)
    for y in range(h):
        row = []
        for x in range(w):
            r, g, b, a = src[y * w + x]
            if ctype == 0:
                v = ((r + g + b) // 3) * mx // 255
                row.append((v,))
                gv = to8(v, depth)
                key = mx // 3 if depth > 1 else 1
                ref.append((gv, gv, gv, 0 if v == key else 255))
            elif ctype == 2:
                s = tuple(c * mx // 255 for c in (r, g, b))
                row.append(s)
                key = (mx // 2, mx // 3, mx // 5)
                ref.append(tuple(to8(c, depth) for c in s) + ((0,) if s == key else (255,)))
            elif ctype == 3:
                i = (r + g * 3 + b * 5) % (1 << depth)
                row.append((i,))
                ref.append(pal[i] + (alphas[i],))
            elif ctype == 4:
                v, al = ((r + g + b) // 3) * mx // 255, a * mx // 255
                row.append((v, al))
                ref.append((to8(v, depth),) * 3 + (to8(al, depth),))
            else:
                s = tuple(c * mx // 255 for c in (r, g, b, a))
                row.append(s)
                ref.append(tuple(to8(c, depth) for c in s))
        rows.append(row)
    if ctype == 0:
        key = mx // 3 if depth > 1 else 1
        trns = struct.pack(">H", key)
    elif ctype == 2:
        trns = struct.pack(">HHH", mx // 2, mx // 3, mx // 5)
    data = png(w, h, ctype, depth, rows, plte, trns, interlace)
    emit(name, "png", data, w, h, rgba_bytes(ref))


for ctype, depths in ((0, (1, 2, 4, 8, 16)), (2, (8, 16)), (3, (1, 2, 4, 8)), (4, (8, 16)), (6, (8, 16))):
    for depth in depths:
        png_case("png_c%d_d%d" % (ctype, depth), 37, 23, ctype, depth)
png_case("png_a7_rgb", 37, 23, 2, 8, interlace=True)
png_case("png_a7_pal4", 13, 11, 3, 4, interlace=True)
png_case("png_a7_tiny", 3, 2, 6, 8, interlace=True)
png_case("png_one", 1, 1, 6, 8)

# --- GIF, by Pillow ---------------------------------------------------------------

import io


def gif_case(name, w, h, colors, interlace=False, transparent=False):
    im = Image.new("RGB", (w, h))
    im.putdata([p[:3] for p in pattern(w, h, colors)])
    q = im.quantize(colors=colors)
    opts = {"interlace": interlace}
    if transparent:
        opts["transparency"] = 0
    b = io.BytesIO()
    q.save(b, "GIF", **opts)
    back = Image.open(io.BytesIO(b.getvalue())).convert("RGBA")
    emit(name, "gif", b.getvalue(), w, h, back.tobytes())


gif_case("gif_2", 37, 23, 2)
gif_case("gif_16", 37, 23, 16)
gif_case("gif_256", 64, 48, 256)
gif_case("gif_interlaced", 64, 48, 64, interlace=True)
gif_case("gif_transparent", 37, 23, 16, transparent=True)

# --- JPEG, by Pillow --------------------------------------------------------------


def smooth(w, h):
    """a photo-like picture: colour changing gently"""
    return [((x * 255 // max(1, w - 1)), (y * 255 // max(1, h - 1)),
             ((x + y) * 255 // max(1, w + h - 2))) for y in range(h) for x in range(w)]


def jpeg_case(name, w, h, mode="RGB", subsampling=0, shift=0, tol=4, expect="ok",
              gentle=False, **opts):
    # (tol: the full-size IDCT is the fast one, within 3 of libjpeg's
    # exact decode on these; the reduced-size ones are exact)
    im = Image.new("RGB", (w, h))
    im.putdata(smooth(w, h) if gentle else [p[:3] for p in pattern(w, h, 5)])
    if mode == "L":
        im = im.convert("L")
    b = io.BytesIO()
    im.save(b, "JPEG", quality=85, subsampling=subsampling, **opts)
    back = Image.open(io.BytesIO(b.getvalue()))
    if shift:
        back.draft(back.mode, ((w + (1 << shift) - 1) >> shift, (h + (1 << shift) - 1) >> shift))
    back = back.convert("RGBA")
    emit(name, "jpg", b.getvalue(), back.size[0], back.size[1], back.tobytes(), shift, tol, expect)


jpeg_case("jpeg_gray", 37, 23, mode="L")
jpeg_case("jpeg_444", 37, 23)
jpeg_case("jpeg_444_restart", 64, 48, restart_marker_blocks=3)
# chroma upsampled by replication here, by a triangle filter in libjpeg:
# alike on a photograph's gentle colour (on colour changing every pixel,
# as the other cases have, they differ by up to ~90 at the edges)
jpeg_case("jpeg_422", 37, 23, subsampling=1, tol=12, gentle=True)
jpeg_case("jpeg_420", 37, 23, subsampling=2, tol=12, gentle=True)
jpeg_case("jpeg_420_restart", 64, 48, subsampling=2, tol=12, gentle=True,
          restart_marker_rows=1)
# scaled: the low frequencies only here, libjpeg's reduced IDCTs fold in
# more of the rest; alike on photographs (on colour changing every pixel
# they differ by up to ~40)
jpeg_case("jpeg_half", 64, 48, shift=1, tol=12, gentle=True)
jpeg_case("jpeg_quarter", 64, 48, shift=2, tol=12, gentle=True)
jpeg_case("jpeg_eighth", 64, 48, shift=3, tol=2)
# progressive: scan by scan, the same coefficients in the end as a
# sequential file's, so as exact
jpeg_case("jpeg_prog_444", 37, 23, progressive=True)
jpeg_case("jpeg_prog_gray", 37, 23, mode="L", progressive=True)
jpeg_case("jpeg_prog_restart", 64, 48, progressive=True, restart_marker_blocks=3)
jpeg_case("jpeg_prog_420", 37, 23, subsampling=2, tol=12, gentle=True, progressive=True)
jpeg_case("jpeg_prog_half", 64, 48, shift=1, tol=12, gentle=True, progressive=True)
jpeg_case("jpeg_prog_quarter", 64, 48, shift=2, tol=12, gentle=True, progressive=True)
jpeg_case("jpeg_prog_eighth", 64, 48, shift=3, tol=2, progressive=True)
# too big to keep every coefficient in the default budget (512 KB): kept
# from a smaller corner and enlarged, so softer, but whole
jpeg_case("jpeg_prog_big", 640, 480, subsampling=0, tol=24, gentle=True, progressive=True)


# --- WebP, by Pillow ----------------------------------------------------------

def webp_case(name, w, h, mode="RGBA", lossless=False, gentle=False, tol=0,
              palette=0, expect="ok", wrap=None, **opts):
    """lossless pixels must come back exact; lossy ones match libwebp's
    own decode (fancy upsampling) exactly too, so tol is 0 unless told"""
    if palette:
        px = [(((x // 3) % palette) * (255 // max(1, palette - 1)),
               ((y // 2) % palette) * (255 // max(1, palette - 1)),
               ((x + y) % palette) * (255 // max(1, palette - 1)),
               255 if (x + y) % 5 or palette < 3 else 0)
              for y in range(h) for x in range(w)]
    elif gentle:
        px = [c + (255,) for c in smooth(w, h)]
    else:
        px = pattern(w, h, 3)
    im = Image.new("RGBA", (w, h))
    im.putdata(px)
    if mode == "RGB":
        im = im.convert("RGB")
    elif mode == "L":
        im = im.convert("L")
    b = io.BytesIO()
    opts.setdefault("quality", 80)
    opts.setdefault("method", 4)
    im.save(b, "WEBP", lossless=lossless, **opts)
    data = b.getvalue()
    if wrap:
        data = wrap(data, w, h)
    back = Image.open(io.BytesIO(data))
    back.load()
    back = back.convert("RGBA")
    emit(name, "webp", data, back.size[0], back.size[1], back.tobytes(), 0, tol, expect)
    return data


def riff(chunks):
    body = b"WEBP"
    for cid, payload in chunks:
        body += cid + struct.pack("<I", len(payload)) + payload
        if len(payload) & 1:
            body += b"\0"
    return b"RIFF" + struct.pack("<I", len(body)) + body


def chunks_of(data):
    at, out = 12, []
    while at + 8 <= len(data):
        cid = data[at:at + 4]
        n = struct.unpack("<I", data[at + 4:at + 8])[0]
        out.append((cid, data[at + 8:at + 8 + n]))
        at += 8 + n + (n & 1)
    return out


def animated(data, w, h):
    """the picture as the first of two frames on a wider canvas"""
    cw, ch = w + 6, h + 4
    pic = [c for c in chunks_of(data) if c[0] in (b"VP8 ", b"VP8L", b"ALPH")]
    frame = struct.pack("<I", 2)[:3] + struct.pack("<I", 1)[:3]  # x=4, y=2
    frame += struct.pack("<I", w - 1)[:3] + struct.pack("<I", h - 1)[:3]
    frame += struct.pack("<I", 100)[:3] + b"\0"
    for cid, payload in pic:
        frame += cid + struct.pack("<I", len(payload)) + payload + (b"\0" if len(payload) & 1 else b"")
    vp8x = bytes([0x12, 0, 0, 0]) + struct.pack("<I", cw - 1)[:3] + struct.pack("<I", ch - 1)[:3]
    anim = struct.pack("<I", 0) + struct.pack("<H", 0)
    return riff([(b"VP8X", vp8x), (b"ANIM", anim), (b"ANMF", frame), (b"ANMF", frame)])


webp_case("webp_lossless_rgba", 37, 23, lossless=True)
webp_case("webp_lossless_rgb", 37, 23, mode="RGB", lossless=True)
webp_case("webp_lossless_big", 200, 150, lossless=True, gentle=True)
webp_case("webp_lossless_pal2", 40, 30, lossless=True, palette=2)
webp_case("webp_lossless_pal4", 40, 30, lossless=True, palette=4)
webp_case("webp_lossless_pal12", 41, 31, lossless=True, palette=12)
webp_case("webp_lossless_pal40", 64, 48, lossless=True, palette=40)
webp_case("webp_lossless_1x1", 1, 1, lossless=True)
webp_case("webp_lossless_exact", 64, 48, lossless=True, gentle=True, method=6)
webp_case("webp_lossy_rgb", 37, 23, mode="RGB", gentle=True)
webp_case("webp_lossy_rgb_sharp", 64, 48, mode="RGB")
webp_case("webp_lossy_rgba", 37, 23, gentle=False)
webp_case("webp_lossy_gray", 33, 17, mode="L", gentle=True)
webp_case("webp_lossy_big", 200, 150, mode="RGB", gentle=True)
webp_case("webp_lossy_1x1", 1, 1, mode="RGB")
webp_case("webp_lossy_16x16", 16, 16, mode="RGB", gentle=True)
webp_case("webp_lossy_q100", 64, 48, mode="RGB", quality=100)
webp_case("webp_lossy_q10", 64, 48, mode="RGB", quality=10)
webp_case("webp_lossy_exactalpha", 64, 48, exact=True)
# photo-like and noisy pictures, big enough for several tiles and
# Huffman groups, at the encoder's slowest, most thorough settings
webp_case("webp_lossless_photo", 160, 120, mode="RGB", lossless=True, gentle=True, method=6, quality=100)
webp_case("webp_lossless_noisy", 128, 96, lossless=True, method=6, quality=100)
webp_case("webp_lossless_noisy_rgb", 97, 61, mode="RGB", lossless=True, method=6)
webp_case("webp_lossless_fast", 97, 61, lossless=True, method=0, quality=0)
webp_case("webp_lossless_wide", 300, 7, lossless=True, gentle=True)
webp_case("webp_lossless_tall", 7, 300, lossless=True)
webp_case("webp_lossy_m0", 97, 61, mode="RGB", method=0)
webp_case("webp_lossy_m6", 97, 61, mode="RGB", method=6, quality=50)
webp_case("webp_lossy_noisy", 97, 61, mode="RGB", quality=30)
webp_case("webp_lossy_photo_big", 320, 240, mode="RGB", gentle=True, quality=75)
webp_case("webp_lossy_alpha_m6", 97, 61, method=6, quality=60)
webp_case("webp_lossy_alpha_q0", 50, 40, quality=0, alpha_quality=0)
webp_case("webp_lossy_alpha_lossy", 50, 40, quality=70, alpha_quality=50)
webp_case("webp_lossy_wide", 300, 7, mode="RGB", gentle=True)
webp_case("webp_lossy_tall", 7, 300, mode="RGB")
webp_case("webp_lossy_17x17", 17, 17, mode="RGB", quality=90)
webp_case("webp_anim_lossless", 20, 12, lossless=True, wrap=animated)
webp_case("webp_anim_lossy", 20, 12, mode="RGB", wrap=animated)



# SVG (only builds with MANX_SVG take it): boxes on whole pixels, so that the
# reference is exact
def svg_case(name, w, h, text, boxes):
    """boxes: (x0, y0, x1, y1, rgba), painted over a transparent picture"""
    px = [(0, 0, 0, 0)] * (w * h)
    for x0, y0, x1, y1, c in boxes:
        for y in range(y0, y1):
            for x in range(x0, x1):
                px[y * w + x] = c
    with open(os.path.join(OUT, name + ".svg"), "wb") as f:
        f.write(text.encode())
    with open(os.path.join(OUT, name + ".rgba"), "wb") as f:
        f.write(b"".join(bytes(p) for p in px))
    lines.append("%s %s.svg %d %d 0 2 ok" % (name, name, w, h))

# (every feature, for the fuzzer; what the test compares is the blue box over it all)
SVG_ALL = ('<svg width="60" height="40" viewBox="0 0 60 40" preserveAspectRatio="xMidYMid slice"><defs>'
    '<linearGradient id="a" x1="0" x2="100%" gradientTransform="rotate(30) scale(.5)"><stop offset="0" stop-color="red"/>'
    '<stop offset="1" stop-color="#00f8" stop-opacity=".5"/></linearGradient>'
    '<radialGradient id="b" xlink:href="#a" cx="50%" cy="50%" r="9" spreadMethod="reflect" gradientUnits="userSpaceOnUse"/>'
    '</defs><style>.c{fill:url(#b);stroke:rgb(1,2,3)}</style><g transform="translate(3 4) skewX(5)" opacity=".7">'
    '<circle class="c" cx="9" cy="9" r="8" stroke-dasharray="3 1.5" stroke-dashoffset="-2"/>'
    '<ellipse cx="30" cy="9" rx="8" ry="4" fill="url(#a)" stroke="lime" stroke-width="2"/>'
    '<rect x="40" y="2" width="9" height="9" rx="3" stroke-linejoin="round" stroke="#123456"/>'
    '<polygon points="1,20 9,30 1,30" stroke="red" stroke-linejoin="miter" stroke-miterlimit="9"/>'
    '<polyline points="12,20 20,30 25,20" fill="none" stroke="red" stroke-linecap="round" stroke-width="3"/>'
    '<line x1="28" y1="20" x2="36" y2="33" stroke="#0f0" stroke-linecap="square"/>'
    '<path fill-rule="evenodd" d="M40 20a5 9 30 1 0 9 3l-3.5.5-2-2h3v4H42zM45 25c1 1 2 2 3 0s2-2 3 0q1 1 2 0t2 0A1 1 0 0 1 50 30z"/>'
    '</g><rect width="60" height="40" fill="blue"/></svg>')

RED, BLACK, BLUE = (255, 0, 0, 255), (0, 0, 0, 255), (0, 0, 255, 255)
svg_case("svg_rect", 20, 10, '<svg xmlns="http://www.w3.org/2000/svg" width="20" height="10">'
    '<rect x="2" y="3" width="10" height="5" fill="#f00"/></svg>', [(2, 3, 12, 8, RED)])
svg_case("svg_viewbox", 40, 20, '\ufeff<?xml version="1.0"?>\n<!-- a > b -->\n<!DOCTYPE svg [<!ENTITY a "b">]>\n'
    '<svg height="20px" viewBox="0 0 20 10"><path fill="currentColor" d="M1 1h4v4h-4z"/></svg>',
    [(2, 2, 10, 10, BLACK)])
svg_case("svg_middle", 30, 10, '<svg width="30" height="10" viewBox="0 0 10 10">'
    '<rect width="10" height="10" style="fill:blue"/></svg>', [(10, 0, 20, 10, BLUE)])
svg_case("svg_bands", 400, 300, '<svg viewBox="0 0 400 300"><rect y="60" width="400" height="200" fill="red"/>'
    '<path stroke="blue" stroke-width="10" d="M100 0v300"/></svg>',
    [(0, 60, 400, 260, RED), (95, 0, 105, 300, BLUE)])
svg_case("svg_all", 60, 40, SVG_ALL, [(0, 0, 60, 40, BLUE)])
svg_case("svg_use", 40, 20, '<svg width="40" height="20"><defs><g id="n"><rect width="4" height="4"/></g></defs>'
    '<symbol id="s" viewBox="0 0 10 10"><path id="p" fill="red" d="M1 1h4v4h-4z"/></symbol>'
    '<clipPath id="c"><path d="M0 0h40v20h-40z"/></clipPath><mask><rect width="40" height="20"/></mask>'
    '<use xlink:href="#s" width="20" height="20"/><use href="#n" x="22" y="3" fill="blue"/>'
    '<g><use href="#none"/><use href="#n" transform="translate(30 10)"/></g></svg>',
    [(2, 2, 10, 10, RED), (22, 3, 26, 7, BLUE), (30, 10, 34, 14, BLACK)])
svg_case("svg_use_itself", 8, 8, '<svg width="8" height="8"><g id="a"><rect width="4" height="4" fill="red"/>'
    '<use href="#a"/><use href="#a"/></g></svg>', [(0, 0, 4, 4, RED)])
svg_case("svg_dash_tiny", 20, 20, '<svg width="20" height="20"><path stroke="red" stroke-width="4" '
    'stroke-dasharray="1e-30 1e-30" d="M0 10h20"/></svg>', [(0, 8, 20, 12, RED)])
svg_case("svg_far", 10, 10, '<svg width="10" height="10"><rect width="1e30" height="5" fill="red"/>'
    '<rect width="5" height="5" fill="blue"/></svg>', [(0, 0, 5, 5, BLUE)])
print("\n".join(lines))
