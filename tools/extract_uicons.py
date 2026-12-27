"""Usage: python3 tools/extract_uicons.py <unpacked @flaticon/flaticon-uicons package> app/renderer/icons.js

Turns chosen Flaticon UIcons glyphs into SVG path data for Clarus (renderer/icons.js)."""
import re, sys, json
from fontTools.ttLib import TTFont
from fontTools.pens.svgPathPen import SVGPathPen
from fontTools.pens.transformPen import TransformPen

pkg = sys.argv[1]; out = sys.argv[2]
SETS = {
  'rr': (pkg + '/css/regular/rounded.css', 'fi-rr-'),
  'solid': (pkg + '/css/solid/rounded.css', 'fi-sr-'),
  'brands': (pkg + '/css/brands/all.css', 'fi-brands-'),
}
WANT = {
  'rr': ['settings','sidebar','expand','microphone','microphone-alt','microphone-slash','headphones','refresh',
         'dot-circle','arrow-left','angle-small-down','arrow-up-right-from-square','info','palette','power',
         'record-vinyl','undo','volume','sparkles','filter','settings-sliders','mask-carnival','wave-sine','ear',
         'music-alt','compress-alt','block-brick','door-open','woman-head','hat-witch','man-head','person-dress',
         'child-head','glasses','person-walking-with-cane','robot','dragon','squirrel','alien','ghost','phone-call',
         'walkie-talkie','megaphone','mountains','moon','sun','window-restore','keyboard','triangle-warning',
         'gamepad','comments','apps','volume-mute','plus-small','cross-small','speaker','sliders-v','users',
         # track icons in the mixer
         'joystick','headset','music-note','guitar','piano','drum','radio','podcast','film','tv-retro',
         'play-alt','browser','globe','laptop','bell','star','heart','bolt','rocket','trophy','crown',
         # phone mic page
         'mobile-notch','wifi','usb-pendrive','download','shield-check','plug-connection','check-circle','lock','qrcode',
         # Settings > Updates
         'cloud-download-alt','time-past','rotate-right','badge-check','cloud-check',
         # Live AI page: captions and voice commands
         'subtitles','language','trash','folder-open','file-edit','comment-dots','microchip','brain',
         'waveform','memo','bullseye','interactive'],
  # the Tools menu on Voice effects
  'solid': ['bolt','headphones','gamepad'],
  'brands': ['instagram','github','discord','spotify','youtube','twitch','android','apple'],
}
HELPERS = r"""
/** One icon as an <svg> element, drawn in the current text colour. */
function uicon(name, className) {
  const svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
  svg.setAttribute('viewBox', UICONS_VIEWBOX);
  svg.setAttribute('aria-hidden', 'true');
  svg.setAttribute('class', className ? `fi ${className}` : 'fi');
  const path = document.createElementNS('http://www.w3.org/2000/svg', 'path');
  path.setAttribute('d', UICONS[name] || '');
  svg.append(path);
  return svg;
}

/** Puts an icon in every element that has a data-icon attribute. */
function fillIcons(root = document) {
  for (const el of root.querySelectorAll('[data-icon]')) {
    el.replaceWith(uicon(el.dataset.icon, el.getAttribute('class') || ''));
  }
}
"""
icons = {}
for key, (css_path, prefix) in SETS.items():
    css = open(css_path).read()
    font_file = re.search(r'src:url\(\.\./([^)]+\.woff2)\)', css).group(1)
    font = TTFont(pkg + '/css/' + font_file)
    cmap = font.getBestCmap(); gs = font.getGlyphSet()
    upm = font['head'].unitsPerEm; asc = font['hhea'].ascent
    for name in WANT[key]:
        m = re.search(r'\.' + re.escape(prefix + name) + r':before\{content:"\\([0-9a-f]+)"\}', css)
        if not m: sys.exit('missing ' + prefix + name)
        g = cmap[int(m.group(1), 16)]
        pen = SVGPathPen(gs, lambda v: ('%.1f' % v).rstrip('0').rstrip('.'))
        gs[g].draw(TransformPen(pen, (1, 0, 0, -1, 0, asc)))
        out_name = {'brands': 'brand-', 'solid': 'solid-'}.get(key, '') + name
        icons[out_name] = pen.getCommands()
    vb = upm
with open(out, 'w') as f:
    f.write('// Icons from Flaticon UIcons (Regular Rounded, Solid Rounded and Brands), "Uicons by Flaticon",\n'
            '// https://www.flaticon.com/uicons. Bundled as path data so the app works offline.\n'
            '// Made by tools/extract_uicons.py from the @flaticon/flaticon-uicons npm package.\n'
            "'use strict';\n\n")
    f.write('const UICONS_VIEWBOX = \'0 0 %d %d\';\n' % (vb, vb))
    f.write('const UICONS = {\n')
    for k, d in icons.items():
        f.write('  %s: %s,\n' % (json.dumps(k), json.dumps(d)))
    f.write('};\n')
    f.write(HELPERS)
print(len(icons), 'icons')
