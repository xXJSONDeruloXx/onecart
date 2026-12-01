"""Draws the OneCart logo (docs/img/logo.svg) in the spirit of the handheld logos of its era: heavy slanted white letters in a thick
blue outline, then wide geometric letters on a blue band. The letters are drawn here, as strokes along centre lines.
   python tools/logo.py"""
import os

BLUE = "#1f00cc"

# "ONE": heavy and slanted, on a 0..100 high cell
HEAVY_W = 24          # letter stroke
HEAVY_OUT = 20        # outline added around it
HEAVY = {
    "O": (44, "M20,18 H24 Q44,18 44,34 V66 Q44,82 24,82 H20 Q0,82 0,66 V34 Q0,18 20,18 Z"),
    "N": (42, "M0,82 V18 L42,82 V18"),
    "E": (36, "M38,18 H0 V82 H38 M0,50 H32"),
}
SLANT = -0.22

# "CART": wide and upright, on the band
WIDE_W = 10
WIDE = {
    "C": (38, "M40,46 H10 Q2,46 2,54 V76 Q2,84 10,84 H40"),
    "A": (42, "M0,84 L21,46 L42,84"),
    "R": (38, "M4,84 V46 H28 Q38,46 38,55.5 Q38,65 28,65 H4 M22,65 L38,84"),
    "T": (36, "M0,46 H36 M18,46 V84"),
}


def heavy_letters(x0):
    out, x = [], x0
    for ch in "ONE":
        w, d = HEAVY[ch]
        out.append((x, d))
        x += w + HEAVY_W + 10
    return out, x - 10 - HEAVY_W


def wide_letters(x0):
    out, x = [], x0
    for ch in "CART":
        w, d = WIDE[ch]
        out.append((x, d))
        x += w + 13
    return out, x - 13


one, one_end = heavy_letters(0)
band_x = one_end + 2
cart, cart_end = wide_letters(band_x + 30)
band_end = cart_end + 24
width = band_end + 40
skew = f"matrix(1,0,{SLANT},1,{-SLANT * 100:.1f},0)"


def paths(letters, cls, w):
    return "\n".join(f'      <path class="{cls}" d="{d}" transform="translate({x},0)" stroke-width="{w}"/>' for x, d in letters)


def silhouette(extra, cls):
    """everything blue: the outline round "ONE" and the band, grown by `extra` (for the rim that shows on dark pages)"""
    w = HEAVY_W + HEAVY_OUT + extra
    band = (f'    <path class="{cls}-band" d="M{band_x - 22},34 H{band_end} V96 H{band_x - 22} Z" '
            f'stroke-width="{extra}" stroke-linejoin="round"/>' if extra else
            f'    <path class="{cls}-band" d="M{band_x - 22},34 H{band_end} V96 H{band_x - 22} Z"/>')
    return f'''    <g transform="{skew}">
{paths(one, cls, w)}
    </g>
{band}'''


svg = f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="-26 -18 {width + 30} 136" role="img" aria-label="OneCart">
  <title>OneCart</title>
  <style>
    path {{ fill: none; stroke-linejoin: round; stroke-linecap: round; }}
    .rim {{ stroke: #ffffff; }}
    .rim-band {{ fill: #ffffff; stroke: #ffffff; }}
    .blue {{ stroke: {BLUE}; }}
    .blue-band {{ fill: {BLUE}; }}
    .heavy {{ stroke: #ffffff; stroke-linejoin: miter; stroke-miterlimit: 1.6; stroke-linecap: butt; }}
    .wide {{ stroke: #ffffff; stroke-linejoin: miter; stroke-linecap: butt; }}
  </style>
{silhouette(8, "rim")}
{silhouette(0, "blue")}
    <g transform="{skew}">
{paths(one, "heavy", HEAVY_W)}
    </g>
{paths(cart, "wide", WIDE_W)}
</svg>
'''
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "docs", "img", "logo.svg")
open(out, "w", newline="\n").write(svg)
print(os.path.normpath(out), width)
