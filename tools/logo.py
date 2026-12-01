"""Draws the OneCart logo, docs/img/logo.svg, in the manner of the early-2000s handheld logos: heavy slanted white letters ("ONE") and
wide geometric letters on a band ("CART"), all inside one blue silhouette. Every letter is a filled shape drawn here.
   python tools/logo.py"""
import os

BLUE = "#1f00cc"
OUTLINE = 11        # the blue around the letters
SLANT = 0.25        # the heavy letters lean right by this much per unit of height

# heavy letters: cap height 100, y down; (advance, path)
HEAVY = {
    "O": (68, "M30,0 H38 Q68,0 68,30 V70 Q68,100 38,100 H30 Q0,100 0,70 V30 Q0,0 30,0 Z "
              "M31,25 Q25,25 25,31 V69 Q25,75 31,75 H37 Q43,75 43,69 V31 Q43,25 37,25 Z"),
    "N": (66, "M0,0 H25 L43,50 V0 H66 V100 H42 L23,50 V100 H0 Z"),
    "E": (58, "M0,0 H58 V24 H25 V39 H52 V61 H25 V76 H58 V100 H0 Z"),
}
HEAVY_GAP = 7

# wide letters: cap height 44; (advance, path)
WIDE = {
    "C": (50, "M50,0 H13 Q0,0 0,13 V31 Q0,44 13,44 H50 V31 H16 Q13,31 13,28 V16 Q13,13 16,13 H50 Z"),
    "A": (57, "M0,44 L22,0 H35 L57,44 H43 L28.5,14.5 L18.5,34 H32 V44 Z"),
    "R": (55, "M0,0 H40 Q53,0 53,13 V17 Q53,27 44,29.5 L55,44 H40 L31,31 H13 V44 H0 Z "
              "M13,11 H37 Q40,11 40,14 V16 Q40,19 37,19 H13 Z"),
    "T": (52, "M0,0 H52 V13 H32.5 V44 H19.5 V13 H0 Z"),
}
WIDE_GAP = 3
WIDE_SCALE = 1.25   # the wide letters are drawn 44 high and shown this much larger
WIDE_TOP = 38       # where they start, in the heavy letters' 0..100
BAND_TOP = 28
BAND_BOTTOM = 100


def place(letters, word, gap):
    out, x = [], 0.0
    for ch in word:
        adv, d = letters[ch]
        out.append((x, d))
        x += adv + gap
    return out, x - gap


one, one_w = place(HEAVY, "ONE", HEAVY_GAP)
cart, cart_w = place(WIDE, "CART", WIDE_GAP)
skew = f"matrix(1,0,{-SLANT},1,{SLANT * 100},0)"     # leans right; the baseline stays put
cart_x = one_w + 24                                    # past the E's foot
band_x0, band_x1 = one_w - 6, cart_x + cart_w * WIDE_SCALE + 10


def heavy(cls):
    return "\n".join(f'      <path class="{cls}" transform="translate({x},0)" d="{d}"/>' for x, d in one)


def wide(cls):
    return "\n".join(f'    <path class="{cls}" transform="translate({cart_x + x * WIDE_SCALE},{WIDE_TOP}) scale({WIDE_SCALE})" d="{d}"/>' for x, d in cart)


band = f"M{band_x0},{BAND_TOP} H{band_x1} V{BAND_BOTTOM} H{band_x0} Z"
pad = OUTLINE + 4
vb = (-pad, -pad, band_x1 + OUTLINE + pad + 4, 100 + 2 * pad)

svg = f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="{vb[0]} {vb[1]} {vb[2]} {vb[3]}" role="img" aria-label="OneCart">
  <title>OneCart</title>
  <style>
    .out {{ fill: {BLUE}; stroke: {BLUE}; stroke-width: {2 * OUTLINE}px; stroke-linejoin: round; }}
    .band {{ fill: {BLUE}; stroke: {BLUE}; stroke-width: {2 * OUTLINE}px; stroke-linejoin: miter; }}
    .ink {{ fill: #ffffff; fill-rule: evenodd; }}
  </style>
  <g transform="{skew}">
{heavy("out")}
  </g>
  <path class="band" d="{band}"/>
  <g transform="{skew}">
{heavy("ink")}
  </g>
{wide("ink")}
</svg>
'''
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "docs", "img", "logo.svg")
open(out, "w", newline="\n").write(svg)
print(os.path.normpath(out))
