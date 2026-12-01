"""Draws the OneCart logo (docs/img/logo.svg): hand-made stroke letters, slanted, in layers (shadow, silver rim, colour, shine).
   python tools/logo.py"""
import os

# each letter: centre lines on a 0..100 high cell, drawn as one thick stroke
LETTERS = {
    "O": (64, "M32,13 H32 Q55,13 55,36 V64 Q55,87 32,87 Q9,87 9,64 V36 Q9,13 32,13 Z"),
    "N": (66, "M10,87 V13 L56,87 V13"),
    "E": (56, "M50,13 H10 V87 H50 M10,50 H42"),
    "C": (60, "M53,22 Q47,13 32,13 Q10,13 10,36 V64 Q10,87 32,87 Q47,87 53,78"),
    "A": (66, "M10,87 V38 Q10,13 33,13 Q56,13 56,38 V87 M10,56 H56"),
    "R": (64, "M10,87 V13 H38 Q56,13 56,31 Q56,50 38,50 H10 M34,50 L56,87"),
    "T": (62, "M6,13 H56 M31,13 V87"),
}
W = 22          # letter stroke
GAP = 14        # space between letters
SLANT = -0.21   # x per y (an italic lean)
WORD = [("ONE", "one"), ("CART", "cart")]

x = 0
glyphs = []
for word, cls in WORD:
    for ch in word:
        adv, d = LETTERS[ch]
        glyphs.append((x, d, cls))
        x += adv + GAP
    x += 12
width = x - GAP - 12

def layer(stroke_class, extra, dx=0, dy=0):
    return "\n".join(f'    <path class="{stroke_class} {cls}" d="{d}" transform="translate({gx + dx},{dy})" stroke-width="{W + extra}"/>'
                     for gx, d, cls in glyphs)

pad = 24
vb_w, vb_h = width + 2 * pad + 14, 214
svg = f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {vb_w} {vb_h}" role="img" aria-label="OneCart">
  <title>OneCart</title>
  <defs>
    <linearGradient id="one" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="#ff9a5a"/><stop offset="1" stop-color="#e0452b"/>
    </linearGradient>
    <linearGradient id="cart" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="#7d73f0"/><stop offset="1" stop-color="#3a2fa8"/>
    </linearGradient>
    <linearGradient id="rim" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="#ffffff"/><stop offset="0.55" stop-color="#dfe3ee"/><stop offset="1" stop-color="#a9b0c4"/>
    </linearGradient>
  </defs>
  <style>
    path {{ fill: none; stroke-linecap: round; stroke-linejoin: round; }}
    .shadow {{ stroke: #1b1650; }}
    .rim {{ stroke: url(#rim); }}
    .body.one {{ stroke: url(#one); }}
    .body.cart {{ stroke: url(#cart); }}
    .shine {{ stroke: #ffffff; opacity: 0.22; }}
    .pill {{ fill: #2a2380; stroke: url(#rim); stroke-width: 3; }}
    .tag {{ fill: #ffffff; font: 700 15px Verdana, 'DejaVu Sans', sans-serif; letter-spacing: 2.5px; }}
  </style>
  <g transform="translate({pad + 4},22) matrix(1,0,{SLANT},1,{-SLANT * 100:.1f},0) scale(1)">
    <g transform="translate(5,7)">
{layer("shadow", 16)}
    </g>
{layer("rim", 16)}
{layer("body", 0)}
    <g transform="translate(-2,-3)">
{layer("shine", -18)}
    </g>
  </g>
  <g transform="translate({vb_w / 2},178)">
    <rect class="pill" x="-170" y="-17" width="340" height="34" rx="17"/>
    <text class="tag" text-anchor="middle" y="6">ONE GAME &#183; ONE CARD</text>
  </g>
</svg>
'''
out = os.path.join(os.path.dirname(__file__), "..", "docs", "img", "logo.svg")
open(out, "w", newline="\n").write(svg)
print(out, vb_w, vb_h)
