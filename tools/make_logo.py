"""Draws the Clarus logo: a hand-drawn microphone with sound lines ")))" above it.

Writes the app icon (src-tauri/icons/icon.png and icon.ico), the window icons and the
tray icons for each accent colour (assets/), and the SVG used in Settings > About
(renderer/logo.js). Run from the clarus folder:

    python3 tools/make_logo.py

Needs Pillow. The strokes wobble a little on purpose, like a pen line; the wobble
is fixed, so every run gives the same files.
"""
import math
import os
import sys

from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
APP = os.path.join(ROOT, 'app')

ACCENTS = {             # icon background for each accent colour
    'orange': (240, 112, 40),
    'blue': (47, 128, 237),
    'red': (226, 61, 61),
}
DEFAULT_ACCENT = 'orange'
WHITE = (255, 255, 255, 255)
MUTE_RED = (229, 72, 77, 255)
MUTED_GREY = (110, 114, 124)   # the tray icon turns grey while the mic is muted


# ---- the drawing, in a 100 x 100 box -------------------------------------------------
def wobble(points, amount, seed):
    """Moves each point a little across the line, like a hand-drawn stroke."""
    out = []
    n = len(points)
    for i, (x, y) in enumerate(points):
        a = points[max(i - 1, 0)]
        b = points[min(i + 1, n - 1)]
        dx, dy = b[0] - a[0], b[1] - a[1]
        length = math.hypot(dx, dy) or 1.0
        nx, ny = -dy / length, dx / length
        t = i / max(n - 1, 1)
        w = amount * (0.6 * math.sin(2 * math.pi * (1.3 * t + seed)) + 0.4 * math.sin(2 * math.pi * (3.1 * t + 2 * seed)))
        out.append((x + nx * w, y + ny * w))
    return out


def arc(cx, cy, r, a0, a1, steps=40):
    """Points along a circle; angles in degrees, 0 = right, 90 = down."""
    return [(cx + r * math.cos(math.radians(a0 + (a1 - a0) * i / steps)),
             cy + r * math.sin(math.radians(a0 + (a1 - a0) * i / steps))) for i in range(steps + 1)]


def line(x0, y0, x1, y1, steps=12):
    return [(x0 + (x1 - x0) * i / steps, y0 + (y1 - y0) * i / steps) for i in range(steps + 1)]


def capsule(cx, top, bottom, r, steps=24):
    """Closed outline of the mic head: two half circles joined by straight sides."""
    pts = arc(cx, top + r, r, 180, 360, steps)
    pts += line(cx + r, top + r, cx + r, bottom - r, 8)[1:]
    pts += arc(cx, bottom - r, r, 0, 180, steps)[1:]
    pts += line(cx - r, bottom - r, cx - r, top + r, 8)[1:]
    return pts


def strokes(simple, waves=3):
    """The logo as a list of strokes (lists of points).

    simple = bolder parts with no wobble, for 16-32 px; waves = how many sound lines.
    """
    cx = 40.0
    if simple:
        head_top, head_bottom, head_r = 18.0, 52.0, 9.5
        holder_cy, holder_r = 42.0, 21.0
    else:
        head_top, head_bottom, head_r = 20.0, 56.0, 11.5
        holder_cy, holder_r = 47.0, 19.0
    head_mid = (head_top + head_bottom) / 2
    jiggle = 0.0 if simple else 0.45
    s = []
    # the head, drawn in one go; the pen runs a little past where it started, as by hand
    head = capsule(cx, head_top, head_bottom, head_r)
    if not simple:
        head = head + head[1:4]
    s.append(('fill' if simple else 'line', wobble(head, jiggle, 0.1)))
    s.append(('line', wobble(arc(cx, holder_cy, holder_r, 172, 8), jiggle, 0.3)))
    stem_top = holder_cy + holder_r
    s.append(('line', wobble(line(cx, stem_top, cx + 0.3, stem_top + 10), jiggle * 0.6, 0.5)))
    s.append(('line', wobble(line(cx - 12, stem_top + 11.5, cx + 12.5, stem_top + 11), jiggle, 0.9)))
    # sound lines ")))" above and to the right of the head
    radii = {0: (), 1: (30,), 2: (28, 42), 3: (25, 35, 45)}[waves]
    for i, r in enumerate(radii):
        s.append(('line', wobble(arc(cx, head_mid, r, -74, -12), jiggle * 1.2, 0.2 + 0.31 * i)))
    return s


def bounds(all_strokes):
    xs = [x for _, pts in all_strokes for x, _ in pts]
    ys = [y for _, pts in all_strokes for _, y in pts]
    return min(xs), min(ys), max(xs), max(ys)


def centred(all_strokes, box=100.0, fill=0.62):
    """Scales and moves the drawing so it sits in the middle of the icon."""
    x0, y0, x1, y1 = bounds(all_strokes)
    scale = fill * box / max(x1 - x0, y1 - y0)
    ox = box / 2 - scale * (x0 + x1) / 2
    oy = box / 2 - scale * (y0 + y1) / 2
    return [(kind, [(ox + scale * x, oy + scale * y) for x, y in pts]) for kind, pts in all_strokes], scale


# ---- raster -------------------------------------------------------------------------------
def draw_pen(draw, pts, width, colour):
    r = width / 2
    draw.line(pts, fill=colour, width=int(round(width)), joint='curve')
    for x, y in (pts[0], pts[-1]):
        draw.ellipse([x - r, y - r, x + r, y + r], fill=colour)


def render(size, accent, simple=False, muted=False, fill=None, pen=None, radius=0.22, waves=3):
    """One icon: a rounded square in the accent colour with the white mic."""
    S = size * 8   # draw large, then shrink, for smooth edges
    img = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    d.rounded_rectangle([0, 0, S - 1, S - 1], radius=int(S * radius), fill=(MUTED_GREY if muted else ACCENTS[accent]) + (255,))
    art, _ = centred(strokes(simple, waves), fill=fill or (0.8 if simple else 0.64))
    k = S / 100.0
    width = (pen or (9.5 if simple else 5.2)) * k
    for kind, pts in art:
        pts = [(x * k, y * k) for x, y in pts]
        if kind == 'fill':
            d.polygon(pts, fill=WHITE)
        draw_pen(d, pts, width, WHITE)
    if muted:
        a, b = (S * 0.16, S * 0.16), (S * 0.84, S * 0.84)
        gap = Image.new('L', (S, S), 0)
        ImageDraw.Draw(gap).line([a, b], fill=255, width=int(S * 0.24))
        img = Image.composite(Image.new('RGBA', (S, S), (0, 0, 0, 0)), img, gap)
        d = ImageDraw.Draw(img)
        draw_pen(d, [a, b], S * 0.12, MUTE_RED)
    return img.resize((size, size), Image.LANCZOS)


# ---- SVG for the About section -------------------------------------------------------------
def svg_markup():
    art, _ = centred(strokes(False))
    paths = []
    for _, pts in art:
        d = 'M' + ' L'.join(f'{x:.1f} {y:.1f}' for x, y in pts)
        paths.append(f'<path d="{d}"/>')
    return ('<svg class="logo" viewBox="0 0 100 100" aria-hidden="true">'
            '<rect width="100" height="100" rx="22" fill="currentColor"/>'
            '<g fill="none" stroke="#fff" stroke-width="5.2" stroke-linecap="round" stroke-linejoin="round">'
            + ''.join(paths) + '</g></svg>')


def small_waves(size):
    """Fewer sound lines at small sizes, so they stay apart."""
    return 1 if size < 32 else 2 if size <= 32 else 3


def main():
    os.makedirs(os.path.join(APP, 'assets'), exist_ok=True)
    icons = os.path.join(APP, 'src-tauri', 'icons')
    os.makedirs(icons, exist_ok=True)

    # App icon and installer icon: one drawing per size, the bold one at 16-32 px.
    sizes = [16, 20, 24, 32, 40, 48, 64, 128, 256]
    images = {n: render(n, DEFAULT_ACCENT, simple=n <= 32, waves=small_waves(n)) for n in sizes}
    images[256].save(os.path.join(icons, 'icon.png'))
    images[256].save(os.path.join(icons, 'icon.ico'), sizes=[(n, n) for n in sizes],
                     append_images=[images[n] for n in sizes if n != 256])

    for accent in ACCENTS:
        # window and taskbar icon while the app runs
        render(256, accent).save(os.path.join(APP, 'assets', f'icon-{accent}.png'))
        # tray: 32 px, with and without the mute slash
        for muted in (False, True):
            tag = f'tray-{accent}' + ('-muted' if muted else '')
            render(32, accent, simple=True, muted=muted, waves=small_waves(32)).save(os.path.join(APP, 'assets', f'{tag}@2x.png'))

    svg = svg_markup()
    with open(os.path.join(APP, 'renderer', 'logo.js'), 'w') as f:
        f.write("// The Clarus logo for Settings > About. Made by tools/make_logo.py.\n'use strict';\n\n")
        f.write('const CLARUS_LOGO = ' + repr(svg).replace("'", "'") + ';\n')
    print('logo written')


if __name__ == '__main__':
    sys.exit(main())
