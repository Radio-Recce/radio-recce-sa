"""Radio Recce SA UI redesign: render the fonts and icons into sigint_assets.h.

Fonts (OFL, in fonts/): Barlow Semi Condensed SemiBold 10 px and Bold 14 px for labels,
B612 Mono Bold 22 px and 32 px for readouts. Rendered 1-bit (no anti-aliasing) with
FreeType's monochrome hinting. Digits get one fixed advance (tabular) in every font, and
the B612 decimal point is narrow so "146.520" has no gap.

Icons: the design's SVG paths, rasterised by headless Edge at 1:1 and thresholded.

Glyph runs use bit 7 for blanks, bit 6 for literal rows and the low six bits for length. Decoded format: rows top to bottom, each row starts on
a new byte, MSB = leftmost pixel. Each glyph is its advance wide, the font height tall.

Run:  python tools/sigint_assets/make_assets.py   (needs Pillow, and Edge for the icons)
"""
import os, pathlib, subprocess, tempfile
from PIL import Image, ImageDraw, ImageFont

HERE = pathlib.Path(__file__).resolve().parent
REPO = HERE.parent.parent
FONTS = HERE / "fonts"
WINFONTS = pathlib.Path(os.environ.get("WINDIR", "C:/Windows")) / "Fonts"

# Stock firmware control characters, drawn as symbols (S_ENTER ... S_DEGREE in nanovna.h)
SPECIAL = {0x16: "\u21b5", 0x17: "\u0394", 0x18: "\u25b8", 0x19: "\u221e", 0x1A: "\u2190",
           0x1B: "\u2192", 0x1C: "\u03c0", 0x1D: "\u00b5", 0x1E: "\u03a9", 0x1F: "\u00b0"}

# name, ttf, px size, line height, first char, last char, extra letter spacing
FONT_SPECS = [
    ("s10", "BarlowSemiCondensed-SemiBold.ttf", 10, 12, 0x16, 0x7E),
    ("s14", "BarlowSemiCondensed-Bold.ttf",     14, 16, 0x16, 0x7E),
    ("m22", "B612Mono-Bold.ttf",                22, 24, 0x20, 0x7E),
    ("m32", "B612Mono-Bold.ttf",                32, 36, 0x20, 0x3A),
]


def fallback_font(px):
    for f in ("seguisym.ttf", "segoeuib.ttf", "arialbd.ttf"):
        p = WINFONTS / f
        if p.exists():
            return ImageFont.truetype(str(p), px)
    return None


def pack_glyph(data, advance):
    """Group consecutive single rows under one token. See ui_glyph."""
    from itertools import groupby
    width = (advance + 7) // 8
    assert len(data) <= 108 and len(data) % width == 0 and len(data) // width < 64
    rows = [data[i:i + width] for i in range(0, len(data), width)]
    result = []
    literal = None
    for row, group in groupby(rows):
        count = len(list(group))
        if count == 1 and any(row):
            if literal is None:
                literal = len(result)
                result.append(0x40)
            result[literal] += 1
            result.extend(row)
        else:
            literal = None
            if any(row):
                result.extend([count, *row])
            else:
                result.append(0x80 | count)
    return result


def render_glyph(font, ch, adv, height, baseline, xoff=0):
    img = Image.new("1", (adv + 8, height), 0)
    d = ImageDraw.Draw(img)
    d.fontmode = "1"
    d.text((xoff + 4, baseline), ch, font=font, fill=1, anchor="ls")
    return img.crop((4, 0, adv + 4, height))


def ink_box(font, ch):
    img = Image.new("1", (80, 80), 0)
    d = ImageDraw.Draw(img)
    d.fontmode = "1"
    d.text((20, 60), ch, font=font, fill=1, anchor="ls")
    return img.getbbox()  # None for space


def make_font(name, ttf, px, line, first, last):
    font = ImageFont.truetype(str(FONTS / ttf), px)
    fb = fallback_font(px)
    asc, desc = font.getmetrics()
    baseline = round((line - (asc + desc)) / 2 + asc)
    mono = ttf.startswith("B612")
    digit_adv = max(round(font.getlength(c)) for c in "0123456789")
    if not mono:
        digit_adv += 1                       # letter-spacing 0.5 px, rounded up for digits
    glyphs = []
    for code in range(first, last + 1):
        ch = SPECIAL.get(code, chr(code))
        f = font
        if code in SPECIAL and fb is not None:
            # Barlow / B612 lack the arrows and symbols: take them from a Windows font
            bb = ink_box(font, ch)
            if bb is None or code in (0x16, 0x18, 0x19, 0x1A, 0x1B):
                f = fb
        if ch.isdigit():
            adv = digit_adv
            w = round(f.getlength(ch))
            img = render_glyph(f, ch, adv, line, baseline, (adv - w) // 2)
        elif mono and ch in ".,":
            # narrow decimal point: its ink plus 2 px each side
            bb = ink_box(f, ch)
            full = render_glyph(f, ch, round(f.getlength(ch)), line, baseline)
            x0, x1 = bb[0] - 20, bb[2] - 20
            adv = (x1 - x0) + 4
            img = Image.new("1", (adv, line), 0)
            img.paste(full.crop((x0, 0, x1, line)), (2, 0))
        else:
            adv = round(f.getlength(ch) + (0 if mono else 0.5))
            if code == 0x20:
                adv = max(adv, px // 4 + 1)
            if f is not font:              # symbol from the fallback: centre its ink
                bb = ink_box(f, ch)
                iw = bb[2] - bb[0] if bb else 0
                adv = max(iw + 2, 4)
                img = render_glyph(f, ch, adv, line, baseline, -(bb[0] - 20) + 1 if bb else 0)
            else:
                img = render_glyph(f, ch, adv, line, baseline)
        glyphs.append((code, adv, img))
    return glyphs, baseline


def pack_rows(img):
    w, h = img.size
    out = []
    px = img.load()
    for y in range(h):
        for bx in range(0, w, 8):
            b = 0
            for i in range(8):
                x = bx + i
                if x < w and px[x, y]:
                    b |= 0x80 >> i
            out.append(b)
    return out


# ---- icons: name, size, svg body (from the design's Icons board) ----------------------
ICONS = [
    ("MENU",  20, '<path d="M3 5h14M3 10h14M3 15h14"/>'),
    ("PREV",  20, '<path d="M12 4l-6 6 6 6"/>'),
    ("NEXT",  20, '<path d="M8 4l6 6-6 6"/>'),
    ("BANDS", 20, '<path d="M5 16V8M10 16V4M15 16v-5"/>'),
    ("PEAK",  20, '<path d="M2 16h5l3-11 3 11h5"/>'),
    ("HOLD",  20, '<path d="M7 4v12M13 4v12"/>'),
    ("REC",   20, '<circle cx="10" cy="10" r="5" fill="currentColor" stroke="none"/>'),
    ("NIGHT", 20, '<path d="M13 3A7 7 0 1 0 17 13A6 6 0 0 1 13 3Z" fill="currentColor" stroke="none"/>'),
    ("BACK",  20, '<path d="M17 10H4M9 5l-5 5 5 5"/>'),
    ("BKSP",  20, '<path d="M7 4h11v12H7l-5-6zM10 8l4 4M14 8l-4 4"/>'),
    ("CLOSE", 20, '<path d="M5 5l10 10M15 5L5 15"/>'),
    ("CHECK", 20, '<path d="M4 10l4 4 8-9"/>'),
    ("SD",    16, '<path d="M3 1h7l3 3v11H3zM6 3v2M9 3v2"/>'),
    ("CLOCK", 16, '<circle cx="8" cy="8" r="6"/><path d="M8 4v4h3"/>'),
    ("BELL",  16, '<path d="M4 12V7a4 4 0 0 1 8 0v5l1 1H3zM7 15h2"/>'),
    ("LOG",   16, '<path d="M2 4h1M6 4h8M2 8h1M6 8h8M2 12h1M6 12h8"/>'),
    ("BATT",  16, '<path d="M1 4h12v8H1zM15 7v2"/>'),          # the level fill is drawn by code
    ("REC16", 16, '<circle cx="8" cy="8" r="4" fill="currentColor" stroke="none"/>'),
    ("CHEV",  16, '<path d="M6 3l5 5-5 5"/>'),
    ("WARN",  24, '<path d="M12 3l10 18H2zM12 10v5M12 18v1"/>'),
]


def render_icons():
    edge = None
    for p in (r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
              r"C:\Program Files\Microsoft\Edge\Application\msedge.exe"):
        if os.path.exists(p):
            edge = p
    if edge is None:
        raise SystemExit("Edge not found: the icons are rasterised with headless Edge")
    W = 32 * len(ICONS)
    parts = []
    for i, (name, s, body) in enumerate(ICONS):
        parts.append(f'<svg style="position:absolute;left:{i*32}px;top:0;color:#fff" width="{s}" height="{s}" '
                     f'viewBox="0 0 {s} {s}" fill="none" stroke="currentColor" stroke-width="2" '
                     f'stroke-linecap="square" shape-rendering="crispEdges">{body}</svg>')
    html = ('<!doctype html><html><body style="margin:0;background:#000;width:%dpx;height:32px">%s</body></html>'
            % (W, "".join(parts)))
    tmp = pathlib.Path(tempfile.mkdtemp())
    (tmp / "icons.html").write_text(html)
    png = tmp / "icons.png"
    import time
    for attempt in range(4):             # Edge sometimes hands the job off and drops it: retry
        subprocess.run([edge, "--headless", "--disable-gpu", "--no-first-run", "--force-device-scale-factor=1",
                        f"--user-data-dir={tmp / ('profile%d' % attempt)}", "--hide-scrollbars",
                        f"--window-size={W},32", f"--screenshot={png}", (tmp / "icons.html").as_uri()],
                       capture_output=True, timeout=90)
        for _ in range(150):
            if png.exists() and png.stat().st_size > 0:
                break
            time.sleep(0.2)
        if png.exists():
            break
    time.sleep(0.5)
    sheet = Image.open(png).convert("L")
    out = []
    for i, (name, s, body) in enumerate(ICONS):
        ic = sheet.crop((i * 32, 0, i * 32 + s, s)).point(lambda v: 255 if v >= 110 else 0).convert("1")
        out.append((name, s, ic))
    return out


def main():
    lines = ["// Generated by tools/sigint_assets/make_assets.py - do not edit.",
             "// Fonts: Barlow Semi Condensed (OFL, Jeremy Tribby), B612 Mono (OFL, Airbus / Intactile).",
             "// Licences: tools/sigint_assets/fonts/OFL-*.txt",
             "#pragma once", ""]
    total = 0
    preview = []
    for name, ttf, px, line, first, last in FONT_SPECS:
        glyphs, base = make_font(name, ttf, px, line, first, last)
        data, offs, advs = [], [], []
        for code, adv, img in glyphs:
            offs.append(len(data))
            advs.append(adv)
            data += pack_glyph(pack_rows(img), adv)
        total += len(data) + 3 * len(glyphs)
        lines.append(f"static const uint8_t sfont_{name}_bits[{len(data)}] = {{")
        for i in range(0, len(data), 24):
            lines.append("  " + ",".join(f"0x{b:02x}" for b in data[i:i + 24]) + ",")
        lines.append("};")
        lines.append(f"static const uint16_t sfont_{name}_offs[{len(offs)}] = {{" + ",".join(map(str, offs)) + "};")
        lines.append(f"static const uint8_t sfont_{name}_adv[{len(advs)}] = {{" + ",".join(map(str, advs)) + "};")
        lines.append(f"const sfont_t sfont_{name} = {{ sfont_{name}_bits, sfont_{name}_offs, sfont_{name}_adv, "
                     f"0x{first:02x}, 0x{last:02x}, {line}, {base} }};")
        lines.append("")
        # preview strip
        wsum = sum(a for _, a, _ in glyphs)
        strip = Image.new("1", (wsum, line), 0)
        x = 0
        for _, a, img in glyphs:
            strip.paste(img, (x, 0)); x += a
        preview.append(strip)
    icons = render_icons()
    for name, s, ic in icons:
        data = pack_rows(ic)
        total += len(data)
        lines.append(f"static const uint8_t sicon_{name.lower()}[{len(data)}] = {{" + ",".join(f"0x{b:02x}" for b in data) + "};")
    lines.append("")
    # the SI_ names are declared in nanovna.h, in this order
    lines.append(f"#define SI_COUNT {len(icons)}")
    for i, (n, _, _) in enumerate(icons):
        lines.append(f"_Static_assert(SI_{n} == {i}, \"icon order differs from nanovna.h\");")
    lines.append("static const uint8_t * const sicon_bits[SI_COUNT] = { " +
                 ", ".join(f"sicon_{n.lower()}" for n, _, _ in icons) + " };")
    lines.append("static const uint8_t sicon_size[SI_COUNT] = { " + ", ".join(str(s) for _, s, _ in icons) + " };")
    lines.append(f"// total asset bytes: {total}")
    (REPO / "sigint_assets.h").write_text("\n".join(lines) + "\n")
    # preview image for a quick check
    W = max(p.size[0] for p in preview + [Image.new("1", (32 * len(icons), 1))])
    H = sum(p.size[1] + 4 for p in preview) + 28
    pv = Image.new("1", (W, H), 0)
    y = 0
    for p in preview:
        pv.paste(p, (0, y)); y += p.size[1] + 4
    for i, (_, s, ic) in enumerate(icons):
        pv.paste(ic, (i * 28, y))
    pv.convert("L").resize((W * 2, H * 2), Image.NEAREST).save(HERE / "preview.png")
    print("sigint_assets.h written,", total, "bytes of font and icon data")


if __name__ == "__main__":
    main()
