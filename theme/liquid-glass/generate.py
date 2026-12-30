#!/usr/bin/env python3
"""Generates the Liquid Glass Plasma Styles: Breeze everywhere, with glassy popups.

Three styles come out of one run: "Liquid Glass" (follows your colour scheme) next to this file,
"Liquid Glass Light" (bright frosted glass with its own light colours) in ../liquid-glass-light, and
"Liquid Glass Dark Frost" (Light's frosted glass in the dark, following your colour scheme) in
../liquid-glass-dark-frost.

Drawn here: dialogs/background (KRunner, Kickoff, the calendar and other popups), the panel's
background (the same glass as a bar, floating or docked), what's lit on it (tasks, the pager's desktops, the
item whose popup is open) and the popups' scrollbars, search fields, tabs, list highlights and header
bands; every other element falls back to the default Breeze style. Base colours follow the active colour scheme.

Plasma measures each element by its bounding box, so every piece is built from fills that stay
inside an exact tile rectangle (no strokes, which would grow the box by half a pixel and misalign
the frame). Re-run after changing the parameters, then reselect the style or restart krunner.
"""

import gzip
import json
import math
from pathlib import Path

HERE = Path(__file__).resolve().parent

R = 26                  # corner radius (logical px); also the corner tile size
MARGIN = 12             # padding between the frame edge and the content
SHADOW = 40             # how far the shadow reaches beyond the frame
SHADOW_ALPHA = 0.24
FILL_TRANSLUCENT = 0.40  # glass tint over KWin's blur
FILL_OPAQUE = 0.94       # compositing without blur
# a faint hairline (white) and inner band, even all round: the light on the rim, and which side it comes from, is
# the Liquid Glass effect's (kwin-effect/shaders/rim.frag)
RIM = {"top": 0.14, "side": 0.14, "bottom": 0.14}
GLOW = {"top": 0.04, "side": 0.04, "bottom": 0.04}   # fading inwards
GLOW_DEPTH = 14          # px the inner band reaches into the glass

C = R
K = 32                   # edge/centre tile length (stretched)
T = SHADOW + C           # shadow tile thickness: SHADOW outside, C under the corner

# The panel (widgets/panel-background): the same glass as a bar, with smaller corners, since it's only
# 44-46 px thick. Floating, it has all four edges; docked, Plasma leaves out the edges against the
# screen's, so the glass runs on past them, and draws the `docked` pieces (Panel.qml tries that prefix
# first, plasma-desktop-tweaks.patch): the same glass without rim or glow, as glass attached to the
# screen's edge has none. KWin's glass reads the corners off the panel's mask.
PANEL_R = 16             # corner radius: two fit across panels down to 32 px thick
PANEL_SHADOW = 24
PANEL_GLOW_DEPTH = 8
PANEL_MARGIN = 4         # the frame's margins, as Breeze's
PANEL_THICK_MARGIN = 8   # thick-*: from the glass's edge to the applets (Plasma adds a small spacing)

# For the Liquid Glass effect alone (liquidglassrc). What shows through a popup is dimmed where it's so bright that the glass
# would come out brighter than this (0..1): over a white window the text on it has a contrast of 5:1 and more then, and the dim
# text beside it 4:1. None: never.
BRIGHTEST_GLASS = 0.365
INNER_LINE = 0           # how dark a line inside the rim is where what's behind is bright, so white glass has an edge there

_defs = []


def gradient(kind, gid, stops, **attrs):
    a = " ".join(f'{k.replace("_", "-")}="{v}"' for k, v in attrs.items())
    s = "".join(f'<stop offset="{o:.4f}" stop-color="{c}" stop-opacity="{op:.4f}"/>' for o, c, op in stops)
    _defs.append(f'<{kind}Gradient id="{gid}" gradientUnits="userSpaceOnUse" {a}>{s}</{kind}Gradient>')
    return f"url(#{gid})"


def ease(alpha, start=0.0, end=1.0, color="#fff", steps=8, power=2.0, reverse=False):
    """Stops fading `alpha` -> 0 between offsets start..end (or 0 -> alpha if reverse)."""
    out = []
    for i in range(steps + 1):
        t = i / steps
        a = alpha * (1 - t) ** power
        out.append((start + (end - start) * t, color, a))
    if reverse:
        out = [(start + end - o, c, a) for o, c, a in reversed(out)]
    return out


def tile(name, x, y, w, h, body):
    # The transparent rect pins the element's bounding box to exactly w x h.
    return f'<g id="{name}" transform="translate({x},{y})"><rect width="{w}" height="{h}" fill="none"/>{body}</g>'


def frame(x0, prefix, fill_opacity, glass=True, mask=False, y0=0):
    """The nine frame pieces at (x0, y0). Mask pieces are plain solid shapes (the blur region)."""
    bg = 'fill="#000"' if mask else f'class="ColorScheme-Background" style="fill:currentColor;fill-opacity:{fill_opacity}"'
    pieces = []

    def corner(name, ox, oy, cx, cy, sweep_start, sweep_end, rim, edge):
        # quarter disc centred on (cx, cy) inside a C x C tile; edge: "top" or "bottom"
        disc = f'M{cx},{cy} L{sweep_start[0]},{sweep_start[1]} A{C},{C} 0 0 1 {sweep_end[0]},{sweep_end[1]} Z'
        body = f'<path d="{disc}" {bg}/>'
        if glass and not mask:
            # Inner glow: a radial band at the weaker neighbouring edge's strength, plus the stronger
            # edge's extra as that edge's own straight band, so the corner meets both edge tiles
            # without a step (one radial band at the top's strength left one where it met the side).
            side, other = GLOW["side"], GLOW[edge]
            base = min(side, other)
            gid = f"{prefix}g-{name}"
            start = (C - 1 - GLOW_DEPTH) / C  # same falloff as the edges: from 1 px in, GLOW_DEPTH deep
            stops = [(0, "#fff", 0), (start, "#fff", 0)] + ease(base, start, (C - 1) / C, reverse=True)
            body += f'<path d="{disc}" fill="{gradient("radial", gid, stops, cx=cx, cy=cy, r=C)}"/>'
            gy = 1 if edge == "top" else C - 1  # where the edge bands start, 1 px inside the frame
            gx = 1 if "left" in name else C - 1
            dy = GLOW_DEPTH if edge == "top" else -GLOW_DEPTH
            dx = GLOW_DEPTH if "left" in name else -GLOW_DEPTH
            for strength, axis, suffix in ((other, (0, gy, 0, gy + dy), "h"), (side, (gx, 0, gx + dx, 0), "v")):
                if strength > base:
                    extra = ease((strength - base) / (1 - base), 0, 1)  # composites to `strength` at the edge
                    x1, y1, x2, y2 = axis
                    body += f'<path d="{disc}" fill="{gradient("linear", gid + suffix, extra, x1=x1, y1=y1, x2=x2, y2=y2)}"/>'
            # 1px rim: ring between radius C-1 and C, as a filled shape
            (sx, sy), (ex, ey) = sweep_start, sweep_end
            ix, iy = cx + (sx - cx) * (C - 1) / C, cy + (sy - cy) * (C - 1) / C
            jx, jy = cx + (ex - cx) * (C - 1) / C, cy + (ey - cy) * (C - 1) / C
            ring = f'M{sx},{sy} A{C},{C} 0 0 1 {ex},{ey} L{jx},{jy} A{C - 1},{C - 1} 0 0 0 {ix},{iy} Z'
            rid = f"{prefix}r-{name}"
            # rim brightness blends from one neighbouring edge to the other along the arc
            rim_grad = gradient("linear", rid, [(0, "#fff", rim[0]), (1, "#fff", rim[1])], x1=sx, y1=sy, x2=ex, y2=ey)
            body += f'<path d="{ring}" fill="{rim_grad}"/>'
        pieces.append(tile(prefix + name, x0 + ox, y0 + oy, C, C, body))

    # corner centres sit at the tile's inner corner
    corner("topleft", 0, 0, C, C, (0, C), (C, 0), (RIM["side"], RIM["top"]), "top")
    corner("topright", C + K, 0, 0, C, (0, 0), (C, C), (RIM["top"], RIM["side"]), "top")
    corner("bottomright", C + K, C + K, 0, 0, (C, 0), (0, C), (RIM["side"], RIM["bottom"]), "bottom")
    corner("bottomleft", 0, C + K, C, 0, (C, C), (0, 0), (RIM["bottom"], RIM["side"]), "bottom")

    def edge(name, ox, oy, w, h, side, rim_rect, glow_axis):
        body = f'<rect width="{w}" height="{h}" {bg}/>'
        if glass and not mask:
            key = "top" if name == "top" else "bottom" if name == "bottom" else "side"
            gid = f"{prefix}g-{name}"
            x1, y1, x2, y2 = glow_axis
            body += f'<rect width="{w}" height="{h}" fill="{gradient("linear", gid, ease(GLOW[key], 0, 1), x1=x1, y1=y1, x2=x2, y2=y2)}"/>'
            rx, ry, rw, rh = rim_rect
            body += f'<rect x="{rx}" y="{ry}" width="{rw}" height="{rh}" fill="#fff" fill-opacity="{RIM[key]}"/>'
        pieces.append(tile(prefix + name, x0 + ox, y0 + oy, w, h, body))

    edge("top", C, 0, K, C, "top", (0, 0, K, 1), (0, 1, 0, 1 + GLOW_DEPTH))
    edge("bottom", C, C + K, K, C, "bottom", (0, C - 1, K, 1), (0, C - 1, 0, C - 1 - GLOW_DEPTH))
    edge("left", 0, C, C, K, "side", (0, 0, 1, K), (1, 0, 1 + GLOW_DEPTH, 0))
    edge("right", C + K, C, C, K, "side", (C - 1, 0, 1, K), (C - 1, 0, C - 1 - GLOW_DEPTH, 0))
    pieces.append(tile(prefix + "center", x0 + C, y0 + C, K, K, f'<rect width="{K}" height="{K}" {bg}/>'))
    return "".join(pieces)


def shadow(x0):
    """Soft shadow outside the frame only, so the glass itself is never darkened from below."""
    pieces = []

    ring0 = R / (R + SHADOW)
    ring = [(0, "#000", 0), (ring0 - 1e-4, "#000", 0)] + ease(SHADOW_ALPHA, ring0, 1, color="#000", power=2.4)
    edge = ease(SHADOW_ALPHA, 0, 1, color="#000", power=2.4)

    def corner(name, ox, oy, cx, cy):
        fill = gradient("radial", f"s-{name}", ring, cx=cx, cy=cy, r=R + SHADOW)
        pieces.append(tile(f"shadow-{name}", x0 + ox, oy, T, T, f'<rect width="{T}" height="{T}" fill="{fill}"/>'))

    def side(name, ox, oy, w, h, shade_rect, axis):
        x1, y1, x2, y2 = axis
        fill = gradient("linear", f"s-{name}", edge, x1=x1, y1=y1, x2=x2, y2=y2)
        sx, sy, sw, sh = shade_rect
        pieces.append(tile(f"shadow-{name}", x0 + ox, oy, w, h, f'<rect x="{sx}" y="{sy}" width="{sw}" height="{sh}" fill="{fill}"/>'))

    corner("topleft", 0, 0, T, T)
    corner("topright", T + K, 0, 0, T)
    corner("bottomleft", 0, T + K, T, 0)
    corner("bottomright", T + K, T + K, 0, 0)
    side("top", T, 0, K, T, (0, 0, K, SHADOW), (0, SHADOW, 0, 0))
    side("bottom", T, T + K, K, T, (0, C, K, SHADOW), (0, C, 0, T))
    side("left", 0, T, T, K, (0, 0, SHADOW, K), (SHADOW, 0, 0, 0))
    side("right", T + K, T, T, K, (C, 0, SHADOW, K), (C, 0, T, 0))
    pieces.append(tile("shadow-center", x0 + T, T, K, K, ""))
    return "".join(pieces)


def hints(y0, thick=None, prefixes=("",)):
    h, x = [], 0

    def rect(id_, w, hh):
        nonlocal x
        h.append(f'<rect id="{id_}" x="{x}" y="{y0}" width="{w}" height="{hh}" fill="#f0f"/>')
        x += max(w, 4) + 4

    rect("hint-stretch-borders", 4, 4)  # stretch edges instead of tiling them
    for p in prefixes:  # KSvg reads a prefixed frame's margins from its own hints
        for s in ("top", "bottom"):
            rect(f"{p}hint-{s}-margin", 4, MARGIN)
            # the glass starts at the frame edge (the shadow is outside, drawn by KWin). Breeze declares its
            # zero insets too; without them PlasmoidHeading falls back to sizing itself from its own
            # position, which loops (plasmashell warns as popups are torn down)
            rect(f"{p}hint-{s}-inset", 4, 0.001)
        for s in ("left", "right"):
            rect(f"{p}hint-{s}-margin", MARGIN, 4)
            rect(f"{p}hint-{s}-inset", 0.001, 4)
    for s in ("top", "bottom"):
        rect(f"shadow-hint-{s}-margin", 4, SHADOW)
        rect(f"shadow-hint-{s}-inset", 4, SHADOW)
    for s in ("left", "right"):
        rect(f"shadow-hint-{s}-margin", SHADOW, 4)
        rect(f"shadow-hint-{s}-inset", SHADOW, 4)
    if thick:  # the panel's padding around its applets (Plasma reads the "thick" prefix's margins)
        rect("thick-center", 4, 4)
        for s in ("top", "bottom"):
            rect(f"thick-hint-{s}-margin", 4, thick)
        for s in ("left", "right"):
            rect(f"thick-hint-{s}-margin", thick, 4)
    return "".join(h), x


def svg(fill_opacity, glass=True, with_shadow=True, thick=None, docked=False):
    _defs.clear()
    span = 2 * C + K
    body = frame(0, "", fill_opacity, glass=glass)
    body += frame(span + 10, "mask-", 1, mask=True)
    if with_shadow:
        body += shadow(2 * (span + 10))
    hint_xml, hint_w = hints(2 * T + K + 10, thick, ("", "docked-") if docked else ("",))
    body += hint_xml
    width = max(2 * (span + 10) + 2 * T + K, hint_w) + 10
    height = 2 * T + K + 10 + SHADOW + 10
    if docked:  # a row of their own below the hints: the docked panel's glass, no rim or glow, and its mask
        body += frame(0, "docked-", fill_opacity, glass=False, y0=height)
        body += frame(span + 10, "mask-docked-", 1, mask=True, y0=height)
        height += span + 10
    style = ('<style type="text/css" id="current-color-scheme">'
             '.ColorScheme-Background{color:#202326;}.ColorScheme-Text{color:#fcfcfc;}</style>')
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="0 0 {width} {height}">'
            f'<defs>{style}{"".join(_defs)}</defs>{body}</svg>')


def panel_svg(fill_opacity, glass=True):
    """widgets/panel-background: the dialogs' frame with the panel's corners, shadow and margins."""
    keys = ("R", "C", "T", "SHADOW", "GLOW_DEPTH", "MARGIN")
    saved = {k: globals()[k] for k in keys}
    globals().update(R=PANEL_R, C=PANEL_R, T=PANEL_SHADOW + PANEL_R, SHADOW=PANEL_SHADOW,
                     GLOW_DEPTH=PANEL_GLOW_DEPTH, MARGIN=PANEL_MARGIN)
    try:
        return svg(fill_opacity, glass=glass, thick=PANEL_THICK_MARGIN, docked=True)
    finally:
        globals().update(saved)


# Scrollbar: Breeze's geometry (6px thick, 3px pill caps, same inset hints) with glassy paint.
SB = 3                   # cap radius / tile size
SB_SLIDER = 0.32         # handle opacity (text colour, so it adapts to light and dark schemes)
SB_HOVER = 0.55
SB_TRACK = 0.07


def scrollbar_svg():
    _defs.clear()
    parts, y = [], 0

    def pill_frame(prefix, x0, y0, opacity):
        fill = f'class="ColorScheme-Text" style="fill:currentColor;fill-opacity:{opacity}"'
        r, k = SB, SB
        caps = {
            "topleft": f'M{r},{r} L0,{r} A{r},{r} 0 0 1 {r},0 Z',
            "topright": f'M0,{r} L0,0 A{r},{r} 0 0 1 {r},{r} Z',
            "bottomright": f'M0,0 L{r},0 A{r},{r} 0 0 1 0,{r} Z',
            "bottomleft": f'M{r},0 L{r},{r} A{r},{r} 0 0 1 0,0 Z',
        }
        pos = {"topleft": (0, 0), "top": (r, 0), "topright": (r + k, 0), "left": (0, r), "center": (r, r),
               "right": (r + k, r), "bottomleft": (0, r + k), "bottom": (r, r + k), "bottomright": (r + k, r + k)}
        for name, (x, yy) in pos.items():
            w = k if name in ("top", "center", "bottom") else r
            h = k if name in ("left", "center", "right") else r
            body = f'<path d="{caps[name]}" {fill}/>' if name in caps else f'<rect width="{w}" height="{h}" {fill}/>'
            parts.append(tile(f"{prefix}-{name}", x0 + x, y0 + yy, w, h, body))
        parts.append(f'<rect id="{prefix}-hint-top-inset" x="{x0 + 20}" y="{y0}" width="3" height="6" fill="#0f0"/>')
        parts.append(f'<rect id="{prefix}-hint-left-inset" x="{x0 + 26}" y="{y0}" width="6" height="3" fill="#0f0"/>')

    for i, (prefix, op) in enumerate((("slider", SB_SLIDER), ("mouseover-slider", SB_HOVER),
                                      ("background-vertical", SB_TRACK), ("background-horizontal", SB_TRACK))):
        pill_frame(prefix, 0, i * 14, op)
    parts.append('<rect id="hint-scrollbar-size" x="40" y="0" width="6" height="6" fill="#f0f"/>')
    parts.append('<rect id="hint-stretch-borders" x="40" y="10" width="2" height="2" fill="#f60"/>')
    style = ('<style type="text/css" id="current-color-scheme">'
             '.ColorScheme-Background{color:#202326;}.ColorScheme-Text{color:#fcfcfc;}</style>')
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="50" height="60" viewBox="0 0 50 60">'
            f'<defs>{style}</defs>{"".join(parts)}</svg>')


# ---------------------------------------------------------------------------- simple glass frames

def glass_frame(prefix, x0, y0, r, fill=None, rim=None, rim_w=1, k=16, inset=(0, 0), color="Text", square=False):
    """Nine stroke-free tiles of a rounded rectangle in the text colour (or another of the scheme's): optional fill and rim
    opacity. It keeps `inset` px off the frame's edges, sideways and up and down. square: with square corners."""
    paint = lambda op: f'class="ColorScheme-{color}" style="fill:currentColor;fill-opacity:{op}"'
    dx, dy = inset
    centres = {"topleft": (r, r, (0, r), (r, 0)), "topright": (0, r, (0, 0), (r, r)),
               "bottomright": (0, 0, (r, 0), (0, r)), "bottomleft": (r, 0, (r, r), (0, 0))}
    cx1, cy1 = dx + r, dy + r  # the corner tiles' size
    pos = {"topleft": (0, 0), "top": (cx1, 0), "topright": (cx1 + k, 0), "left": (0, cy1), "center": (cx1, cy1),
           "right": (cx1 + k, cy1), "bottomleft": (0, cy1 + k), "bottom": (cx1, cy1 + k), "bottomright": (cx1 + k, cy1 + k)}
    rims = {"top": (0, 0, k, rim_w), "bottom": (0, r - rim_w, k, rim_w), "left": (0, 0, rim_w, k), "right": (r - rim_w, 0, rim_w, k)}
    out = []
    for name, (x, y) in pos.items():
        w = k if name in ("top", "center", "bottom") else r
        h = k if name in ("left", "center", "right") else r
        body = ""
        if name in centres and square:
            if fill:
                body += f'<rect width="{r}" height="{r}" {paint(fill)}/>'
            if rim:  # an L along the two outer sides
                rx, ry = 0 if "left" in name else r - rim_w, 0 if "top" in name else r - rim_w
                body += (f'<rect y="{ry}" width="{r}" height="{rim_w}" {paint(rim)}/>'
                         f'<rect x="{rx}" y="{rim_w if ry == 0 else 0}" width="{rim_w}" height="{r - rim_w}" {paint(rim)}/>')
        elif name in centres:
            cx, cy, (sx, sy), (ex, ey) = centres[name]
            if fill:
                body += f'<path d="M{cx},{cy} L{sx},{sy} A{r},{r} 0 0 1 {ex},{ey} Z" {paint(fill)}/>'
            if rim:
                ri = r - rim_w
                ix, iy = cx + (sx - cx) * ri / r, cy + (sy - cy) * ri / r
                jx, jy = cx + (ex - cx) * ri / r, cy + (ey - cy) * ri / r
                body += (f'<path d="M{sx},{sy} A{r},{r} 0 0 1 {ex},{ey} L{jx},{jy} A{ri},{ri} 0 0 0 {ix},{iy} Z" '
                         f'{paint(rim)}/>')
        else:
            if fill:
                body += f'<rect width="{w}" height="{h}" {paint(fill)}/>'
            if rim and name in rims:
                rx, ry, rw, rh = rims[name]
                body += f'<rect x="{rx}" y="{ry}" width="{rw}" height="{rh}" {paint(rim)}/>'
        ox, oy = dx if "left" in name else 0, dy if "top" in name else 0
        if ox or oy:
            body = f'<g transform="translate({ox},{oy})">{body}</g>'
        out.append(tile(f"{prefix}-{name}", x0 + x, y0 + y, w if x == cx1 else cx1, h if y == cy1 else cy1, body))
    return "".join(out)


HEADING = {"band": 0.04, "line": 0.10}  # PlasmoidHeading: a quiet tint and a hairline (text colour)
def heading_svg():
    """widgets/plasmoidheading: the header (and footer) band of applet popups. It spans the popup to its
    frame edge, so it takes the glass's corner radius on the outer side, a hairline on the inner side
    and margins equal to the popup's."""
    paint = lambda op: f'class="ColorScheme-Text" style="fill:currentColor;fill-opacity:{op}"'
    r, k, band, line = R, K, HEADING["band"], HEADING["line"]
    parts = ['<rect id="hint-stretch-borders" x="0" y="0" width="2" height="2" fill="#f60"/>']

    def quarter(cx, cy, sx, sy, ex, ey):
        return f'<path d="M{cx},{cy} L{sx},{sy} A{r},{r} 0 0 1 {ex},{ey} Z" {paint(band)}/>'

    def piece(prefix, name, x, y, w, h, body):
        parts.append(tile(f"{prefix}-{name}", x, y, w, h, body))

    for prefix, y0, flip in (("header", 10, False), ("footer", 10 + r + k + 10, True)):
        x0 = 0
        # rows from the outer edge inwards: rounded corners + band, stretchable band, hairline
        outer_y, mid_y, line_y = (y0 + 1 + k, y0 + 1, y0) if flip else (y0, y0 + r, y0 + r + k)
        o, i = ("bottom", "top") if flip else ("top", "bottom")
        if flip:
            piece(prefix, "bottomleft", x0, outer_y, r, r, quarter(r, 0, r, r, 0, 0))
            piece(prefix, "bottomright", x0 + r + k, outer_y, r, r, quarter(0, 0, r, 0, 0, r))
        else:
            piece(prefix, "topleft", x0, outer_y, r, r, quarter(r, r, 0, r, r, 0))
            piece(prefix, "topright", x0 + r + k, outer_y, r, r, quarter(0, r, 0, 0, r, r))
        piece(prefix, o, x0 + r, outer_y, k, r, f'<rect width="{k}" height="{r}" {paint(band)}/>')
        for name, x, w in (("left", x0, r), ("center", x0 + r, k), ("right", x0 + r + k, r)):
            piece(prefix, name, x, mid_y, w, k, f'<rect width="{w}" height="{k}" {paint(band)}/>')
        for name, x, w in ((f"{i}left", x0, r), (i, x0 + r, k), (f"{i}right", x0 + r + k, r)):
            piece(prefix, name, x, line_y, w, 1, f'<rect width="{w}" height="1" {paint(line)}/>')
        parts.append(margins(prefix, x0 + 2 * r + k + 10, y0, MARGIN, MARGIN, MARGIN, MARGIN))
    return standalone(parts, 2 * r + k + 30, 2 * (r + k + 1) + 40)


def margins(prefix, x0, y0, top, bottom, left, right):
    # a zero-sized rect is not an element at all, so "no margin" is a sliver (as in Breeze)
    top, bottom, left, right = (v if v else 0.001 for v in (top, bottom, left, right))
    return (f'<rect id="{prefix}-hint-top-margin" x="{x0}" y="{y0}" width="2" height="{top}" fill="#f0f"/>'
            f'<rect id="{prefix}-hint-bottom-margin" x="{x0 + 4}" y="{y0}" width="2" height="{bottom}" fill="#f0f"/>'
            f'<rect id="{prefix}-hint-left-margin" x="{x0 + 8}" y="{y0}" width="{left}" height="2" fill="#f0f"/>'
            f'<rect id="{prefix}-hint-right-margin" x="{x0 + 8}" y="{y0 + 4}" width="{right}" height="2" fill="#f0f"/>')


def standalone(parts, width, height):
    style = ('<style type="text/css" id="current-color-scheme">'
             '.ColorScheme-Background{color:#202326;}.ColorScheme-Text{color:#fcfcfc;}</style>')
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="0 0 {width} {height}">'
            f'<defs>{style}</defs>{"".join(parts)}</svg>')


# Search/text fields: translucent well with a hairline rim; brighter rim and a soft halo on focus.
LE_R = 10
FIELD = {"base_fill": 0.06, "base_rim": 0.08, "hover": 0.16, "focus": 0.28, "halo": 0.06}
def lineedit_svg():
    ff = LE_R + 2  # the focus halo sits 2px outside the field
    parts = [
        glass_frame("base", 0, 0, LE_R, fill=FIELD["base_fill"], rim=FIELD["base_rim"]),
        margins("base", 200, 0, 6, 6, 9, 9),
        glass_frame("hover", 0, 60, LE_R, rim=FIELD["hover"]),
        margins("hover", 200, 60, 0, 0, 0, 0),
        glass_frame("focus", 0, 120, LE_R, rim=FIELD["focus"]),
        margins("focus", 200, 120, 0, 0, 0, 0),
        glass_frame("focusframe", 0, 180, ff, rim=FIELD["halo"], rim_w=2),
        margins("focusframe", 200, 180, 2, 2, 2, 2),
        '<rect id="hint-focus-over-base" x="220" y="0" width="2" height="2" fill="#f60"/>',
        '<rect id="hint-stretch-borders" x="220" y="6" width="2" height="2" fill="#f60"/>',
    ]
    return standalone(parts, 240, 250)


# Buttons: frosted like the taskbar's, where Breeze has opaque boxes with a blue frame; as round as those of KDE's programs
# (Breeze's). A checkbox is a button's frame of 16 px in Plasma, and KSvg draws corner tiles at their size, so not much rounder.
BUTTON_R = 5
BUTTON = {"normal": 0.08, "hover": 0.06, "pressed": 0.12, "tool-hover": 0.10, "tool-pressed": 0.18, "rim": 0.12, "focus": 0.30}
def button_svg():
    # hover and focus lie over the button (hover fits it, focus stands 2 px out); so does pressed, over normal
    rim, ring = {"rim": BUTTON["rim"]}, {"rim": BUTTON["focus"], "rim_w": 2}
    frames = [("normal", 0, 6, rim), ("hover", 0, 0, rim), ("pressed", 0, 6, rim), ("focus", 2, 2, ring),
              ("toolbutton-hover", 0, 4, {}), ("toolbutton-pressed", 0, 4, {}), ("toolbutton-focus", 2, 2, ring)]
    parts = ['<rect id="hint-stretch-borders" x="90" y="0" width="2" height="2" fill="#f60"/>']
    for i, (prefix, out, margin, look) in enumerate(frames):
        fill = BUTTON.get(prefix.replace("toolbutton", "tool")) if look is not ring else None
        parts.append(glass_frame(prefix, 0, 50 * i, BUTTON_R + out, fill=fill, **look) + margins(prefix, 60, 50 * i + 4, *(margin,) * 4))
    return standalone(parts, 100, 50 * len(frames))


# List highlights (KRunner results, Kickoff, menus in popups): frosted pills instead of blue.
VI_R = 12
HIGHLIGHT = {"hover": 0.06, "selected": 0.12, "selected+hover": 0.15}
def viewitem_svg():
    parts = [
        glass_frame("normal", 0, 0, VI_R),
        glass_frame("hover", 0, 50, VI_R, fill=HIGHLIGHT["hover"]),
        glass_frame("selected", 0, 100, VI_R, fill=HIGHLIGHT["selected"]),
        glass_frame("selected+hover", 0, 150, VI_R, fill=HIGHLIGHT["selected+hover"]),
        '<rect id="hint-stretch-borders" x="60" y="0" width="2" height="2" fill="#f60"/>',
    ]
    return standalone(parts, 80, 200)


# What's lit on the panel and in the popups' tab bars, in the text colour like the list highlights, where Breeze has blue boxes
# with a line along one edge. On the panel it fills the glass from edge to edge, square, without a rim (it would double the
# glass's own); a popup's tab keeps off the edges and has the buttons' small corners. A style's file stands in for all of
# Breeze's, so all its elements are here (but for the left, top and right panels' own, which fall back to these).
LIT_R = BUTTON_R
LIT_GAP = 4              # a tab from its popup's edge, and the pager's desktops from the panel's
PAGER_WINDOW_R = 3       # a window with round corners in the pager (to scale it would be a third of a pixel)
LIT = {"minimized": 0.03, "normal": 0.07, "hover": 0.13, "active": 0.19, "active+hover": 0.24, "rim": 0.12}


def lit(prefix, x0, y0, state, inset, margin, rim=False, color="Text", opacity=None, square=False):
    """What's lit: its frame, and its padding (top, bottom, left, right) beside it."""
    return (glass_frame(prefix, x0, y0, LIT_R, fill=opacity or LIT[state], rim=LIT["rim"] if rim else None, inset=inset, color=color, square=square)
            + margins(prefix, x0 + 50, y0, *margin))


def round_corner(r, n=2.0, w=None, h=None):
    """A top left corner that reaches r px along both edges (n 2: a quarter circle; more: a squircle), as its size and the points
    from its lower end to its upper right one. With w and h only that much of it: what's left of the curve there, a fraction of a
    pixel, runs out towards the ends."""
    w, h = w or r, h or r
    off = lambda along: r - (r ** n - (r - along) ** n) ** (1 / n)  # how far the curve is from the one edge, that far along it
    left, above = off(h), off(w)
    turns = [math.pi / 2 * i / 96 for i in range(97)]
    points = [(r - r * math.cos(t) ** (2 / n), r - r * math.sin(t) ** (2 / n)) for t in turns]
    inside = [(x - left * (y / h) ** 3, y - above * (x / w) ** 3) for x, y in points if x < w and y < h]
    return w, h, [(0, h), *inside, (w, 0)]


SQUARE = (4, 4, [(0, 0)])  # a corner that isn't round, as round_corner() gives them


def matched_corner(r, gap, **size):
    """The corner of what lies `gap` px off both edges in the glass's corner of radius r, as far from the curve the effect draws
    there (kwin-effect/shaders/outline.glsl, soft 1) as from the edges."""
    reach, middle = r * 2.15, r * 0.342893
    both = 2 * middle - 2 * gap * (1 - math.sqrt(0.5))  # how far in its own middle lies, from both edges together
    return round_corner(reach - gap, -math.log(2) / math.log(1 - both / (2 * (reach - gap))), **size)


def lit_frame(prefix, x0, y0, state, inset, corners, others, k=16):
    """A lit frame without a rim whose corners differ (round_corner()s by name, and one for all the others), `inset` px (left, top,
    right, bottom) off the frame's edges. Tiles in one row or column are as large as the largest corner there."""
    paint = f'class="ColorScheme-Text" style="fill:currentColor;fill-opacity:{LIT[state]}"'
    left, top, right, bottom = inset
    corner = lambda name: corners.get(name, others)
    size = lambda axis, *names: max(corner(name)[axis] for name in names)
    columns = [("left", 0, left, size(0, "topleft", "bottomleft")), ("", left + size(0, "topleft", "bottomleft"), 0, k)]
    columns.append(("right", columns[1][1] + k, 0, size(0, "topright", "bottomright")))
    rows = [("top", 0, top, size(1, "topleft", "topright")), ("", top + size(1, "topleft", "topright"), 0, k)]
    rows.append(("bottom", rows[1][1] + k, 0, size(1, "bottomleft", "bottomright")))
    out = []
    for column, x, dx, w in columns:
        for row, y, dy, h in rows:
            name = row + column or "center"
            points = [(0, h), (0, 0), (w, 0), (w, h)]
            if row and column:
                points = [(0, h), *corner(name)[2], (w, 0), (w, h)]
                points = [(w - px if column == "right" else px, h - py if row == "bottom" else py) for px, py in points]
            path = " ".join(f"{px + dx:.3f},{py + dy:.3f}" for px, py in points)
            out.append(tile(f"{prefix}-{name}", x0 + x, y0 + y, w + dx + (right if column == "right" else 0),
                            h + dy + (bottom if row == "bottom" else 0), f'<polygon points="{path}" {paint}/>'))
    return "".join(out)


def tasks_svg():
    """widgets/tasks: a window's button in the task manager, and the dots on one that stands for several."""
    states = {"normal": ("normal", {}), "minimized": ("minimized", {}), "hover": ("hover", {}), "launcher-hover": ("hover", {}),
              "focus": ("active", {}), "focus-hover": ("active+hover", {}),
              "attention": ("active", {"color": "NeutralText", "opacity": 0.42}),
              "progress": ("active", {"color": "PositiveText", "opacity": 0.36})}
    parts = ['<rect id="hint-stretch-borders" x="90" y="0" width="2" height="2" fill="#f60"/>']
    for i, (prefix, (state, more)) in enumerate(states.items()):
        parts.append(lit(prefix, 0, i * 50, state, (1, 0), (4, 4, 5, 5), square=True, **more))  # (2 px between windows)
    # two dots between the icon and the glass's edge (they're anchored to that)
    dot = lambda x, y: f'<circle cx="{x}" cy="{y}" r="1.25" class="ColorScheme-Text" style="fill:currentColor;fill-opacity:0.8"/>'
    mid = 2
    for i, side in enumerate(("bottom", "top", "left", "right")):
        w, h, spots = (8, 4, ((2, mid), (6, mid))) if side in ("bottom", "top") else (4, 8, ((mid, 2), (mid, 6)))
        parts.append(tile(f"group-expander-{side}", 100, i * 20, w, h, "".join(dot(*spot) for spot in spots)))
    return standalone(parts, 120, len(states) * 50)


def pager_svg():
    """widgets/pager: a desktop in the pager, square as the screen is. Its insets, which Plasma has no use for here, are how round
    plasma-desktop-tweaks.patch draws the windows in it that have round corners."""
    parts = ['<rect id="hint-stretch-borders" x="90" y="0" width="2" height="2" fill="#f60"/>']
    for i, (prefix, state) in enumerate((("normal", "normal"), ("hover", "hover"), ("active", "active"))):
        parts.append(lit(prefix, 0, i * 50, state, (1, 0), (2, 2, 2, 2), rim=prefix == "active", square=True))
        parts += [f'<rect id="{prefix}-hint-{side}-inset" x="{75 + 5 * j}" y="{i * 50}" width="{w}" height="{h}" fill="#0f0"/>'
                  for j, (side, w, h) in enumerate((("top", 2, PAGER_WINDOW_R), ("bottom", 2, PAGER_WINDOW_R),
                                                         ("left", PAGER_WINDOW_R, 2), ("right", PAGER_WINDOW_R, 2)))]
    return standalone(parts, 110, 150)


def tabbar_svg():
    """widgets/tabbar: the tab that's open in a tab bar (Kickoff's footer), and (open-item: plasma-desktop-tweaks.patch) the
    panel's item whose popup is open. Two lie in the glass's own corner and follow it: the item at a floating panel's round end
    (open-item-left-end, -right-end), which fills it, and the first tab in Kickoff's footer (south-active-tab-left-end,
    -right-end), as far from its side as from its bottom. plasma-desktop-tweaks.patch lays them out from the glass's very edge."""
    parts = ['<rect id="hint-stretch-borders" x="90" y="0" width="2" height="2" fill="#f60"/>',
             lit("open-item", 0, 0, "active", (0, 0), (4, 4, 7, 7), square=True)]
    # (Breeze's padding: the tabs' own)
    for i, (side, margin) in enumerate({"south": (10, 10, 6, 6), "north": (10, 10, 6, 6), "west": (5, 5, 4, 8), "east": (5, 5, 8, 4)}.items()):
        parts.append(lit(f"{side}-active-tab", 0, 50 * (i + 1), "active", (3, 4), margin))
    # (a panel's end is a half circle. Two rows of 16 px tiles would lie over each other on a 32 px panel, a bright line, so these
    # are a pixel shorter than the corner; the tab's are as high as fits its footer)
    end = round_corner(PANEL_R, w=PANEL_R - 1, h=PANEL_R - 1)
    tab = matched_corner(R, LIT_GAP, w=40, h=30)
    for i, (side, corners) in enumerate({"left": ("topleft", "bottomleft"), "right": ("topright", "bottomright"),
                                         "top": ("topleft", "topright"), "bottom": ("bottomleft", "bottomright")}.items()):
        parts.append(lit_frame(f"open-item-{side}-end", 110, 100 * i, "active", (0,) * 4, dict.fromkeys(corners, end), SQUARE))
        # what's 7 px off the straight side looks centred 10 px off the round one: the lit shape's centre of area, on a 32 px panel
        parts.append(margins(f"open-item-{side}-end", 160, 100 * i, *(10 if s == side else 7 for s in ("top", "bottom", "left", "right"))))
    for i, side in enumerate(("left", "right")):
        inset = (LIT_GAP, LIT_GAP, 3, LIT_GAP) if side == "left" else (3, LIT_GAP, LIT_GAP, LIT_GAP)
        parts.append(lit_frame(f"south-active-tab-{side}-end", 190, 100 * i, "active", inset, {f"bottom{side}": tab}, round_corner(LIT_R)))
        parts.append(margins(f"south-active-tab-{side}-end", 270, 100 * i, 10, 10, 6, 6))
    return standalone(parts, 300, 400)


# ---------------------------------------------------------------------------- variants

# Plasma colours for the light style, on top of Breeze Light: macOS-like near-white glass and
# near-black text. Only Plasma (panel, popups, KRunner) uses these; apps keep your colour scheme.
LIGHT_COLORS = {
    "Colors:Window": {"BackgroundNormal": "245,245,247", "BackgroundAlternate": "236,236,240", "ForegroundNormal": "29,29,31"},
    "Colors:View": {"BackgroundNormal": "255,255,255", "BackgroundAlternate": "245,245,247", "ForegroundNormal": "29,29,31"},
    "Colors:Button": {"BackgroundNormal": "250,250,252", "ForegroundNormal": "29,29,31"},
    "Colors:Tooltip": {"BackgroundNormal": "245,245,247", "ForegroundNormal": "29,29,31"},
    "Colors:Header": {"BackgroundNormal": "236,236,240", "BackgroundAlternate": "245,245,247", "ForegroundNormal": "29,29,31"},
}

VARIANTS = {
    "liquid-glass": {
        "name": "Liquid Glass",
        "description": "Breeze with translucent, light-catching glass popups (follows your colour scheme)",
        "settings": {},
    },
    "liquid-glass-light": {
        "name": "Liquid Glass Light",
        "description": "Bright frosted glass with dark text, like macOS in light mode",
        "colors": LIGHT_COLORS,
        "settings": {  # brighter, more opaque glass; white rims so edges read on light wallpapers, kept
                       # even all round with little inner glow, so the glass looks flat, not bevelled
            "FILL_TRANSLUCENT": 0.62, "FILL_OPAQUE": 0.97, "SHADOW_ALPHA": 0.18,
            "RIM": {"top": 0.40, "side": 0.40, "bottom": 0.40},
            "GLOW": {"top": 0.05, "side": 0.05, "bottom": 0.05},
            "FIELD": {"base_fill": 0.05, "base_rim": 0.10, "hover": 0.18, "focus": 0.30, "halo": 0.06},
            "HIGHLIGHT": {"hover": 0.05, "selected": 0.09, "selected+hover": 0.12},
            "LIT": {"minimized": 0.025, "normal": 0.05, "hover": 0.09, "active": 0.14, "active+hover": 0.18, "rim": 0.08},
            "SB_SLIDER": 0.30, "SB_HOVER": 0.50, "SB_TRACK": 0.06,
            "HEADING": {"band": 0.035, "line": 0.12},
            "BRIGHTEST_GLASS": None, "INNER_LINE": 0.14,
        },
    },
    "liquid-glass-dark-frost": {
        "name": "Liquid Glass Dark Frost",
        "description": "Frosted glass in the dark, like Liquid Glass Light's, with the waves beneath the frost (follows your colour scheme)",
        "settings": {  # a deeper tint than the dark glass's, so light text reads over the heavier frost; rims
                       # kept fairly even and little inner glow, as Light's, so the glass looks flat
            "FILL_TRANSLUCENT": 0.50,
            "RIM": {"top": 0.12, "side": 0.12, "bottom": 0.12},
            "GLOW": {"top": 0.03, "side": 0.03, "bottom": 0.03},
        },
    },
}


def effect_numbers():
    """liquidglassrc: what the effect has to know to draw the same glass itself, along the outline it gives it."""
    tint = 0x23 / 255  # (the default scheme's; what's in use is read off the window)
    brightest = 1 if BRIGHTEST_GLASS is None else (BRIGHTEST_GLASS - tint * FILL_TRANSLUCENT) / (1 - FILL_TRANSLUCENT)
    frame = lambda name, r, depth, size: (f"[{name}]\nradius={r}\nhairline={RIM['side']}\nglow={GLOW['side']}\nglowDepth={depth}\n"
                                          f"shadow={SHADOW_ALPHA}\nshadowSize={size}\n")
    return ("# What generate.py drew this style with, for the Liquid Glass effect (kwin-effect/glasssettings.cpp)\n"
            f"[Glass]\nbrightest={brightest:.3f}\ninnerLine={INNER_LINE}\n\n"
            + frame("Popup", R, GLOW_DEPTH, SHADOW) + "\n" + frame("Panel", PANEL_R, PANEL_GLOW_DEPTH, PANEL_SHADOW))


def write(out, rel, content):
    p = out / rel
    p.parent.mkdir(parents=True, exist_ok=True)
    with gzip.open(p, "wt", encoding="utf-8") as f:
        f.write(content)


def light_colors(overrides):
    """Breeze Light's Plasma colours with the overrides applied, as KDE colour-scheme text."""
    import configparser
    cp = configparser.ConfigParser(interpolation=None)
    cp.optionxform = str  # keys are case-sensitive
    cp.read("/usr/share/plasma/desktoptheme/breeze-light/colors")
    if not cp.sections():
        raise SystemExit("Breeze Light's colours (/usr/share/plasma/desktoptheme/breeze-light/colors) not found")
    for section, keys in overrides.items():
        for k, v in keys.items():
            cp[section][k] = v
    from io import StringIO
    buf = StringIO()
    cp.write(buf, space_around_delimiters=False)
    return buf.getvalue()


def generate(style_id, variant):
    out = HERE.parent / style_id
    defaults = {k: globals()[k] for k in variant["settings"]}
    globals().update(variant["settings"])
    try:
        write(out, "translucent/dialogs/background.svgz", svg(FILL_TRANSLUCENT))
        write(out, "dialogs/background.svgz", svg(FILL_OPAQUE))
        write(out, "opaque/dialogs/background.svgz", svg(1.0, glass=False))  # no compositing: no blur or shadow
        write(out, "solid/dialogs/background.svgz", svg(1.0, glass=False))
        write(out, "translucent/widgets/panel-background.svgz", panel_svg(FILL_TRANSLUCENT))
        write(out, "widgets/panel-background.svgz", panel_svg(FILL_OPAQUE))
        write(out, "opaque/widgets/panel-background.svgz", panel_svg(1.0, glass=False))
        write(out, "widgets/scrollbar.svgz", scrollbar_svg())
        write(out, "widgets/lineedit.svgz", lineedit_svg())
        write(out, "widgets/button.svgz", button_svg())
        write(out, "widgets/viewitem.svgz", viewitem_svg())
        write(out, "widgets/plasmoidheading.svgz", heading_svg())
        write(out, "widgets/tasks.svgz", tasks_svg())
        write(out, "widgets/pager.svgz", pager_svg())
        write(out, "widgets/tabbar.svgz", tabbar_svg())
        (out / "liquidglassrc").write_text(effect_numbers())
    finally:
        globals().update(defaults)
    meta = {
        "KPlugin": {
            "Id": style_id,
            "Name": variant["name"],
            "Description": variant["description"],
            "Authors": [{"Name": "Generated with Claude Code"}],
            "License": "LGPL-2.0-or-later",
            "Version": "1.1",
        },
        "X-Plasma-API": "5.0",
    }
    (out / "metadata.json").write_text(json.dumps(meta, indent=4) + "\n")
    # No adaptive transparency: Plasma's panels would turn opaque (solid/widgets/panel-background, Breeze's)
    # whenever a window touches them, which is just when a floating panel docks; without it they stay
    # glass, docked or floating, and their settings don't offer an opacity
    (out / "plasmarc").write_text(
        "[Wallpaper]\ndefaultWallpaperTheme=Next\ndefaultFileSuffix=.png\ndefaultWidth=1920\ndefaultHeight=1080\n\n"
        "[AdaptiveTransparency]\nenabled=false\n")
    colors = out / "colors"
    if "colors" in variant:
        colors.write_text(light_colors(variant["colors"]))
    elif colors.exists():
        colors.unlink()  # no colours file: follow the system colour scheme
    print("wrote", out)


def main():
    for style_id, variant in VARIANTS.items():
        generate(style_id, variant)


if __name__ == "__main__":
    main()
