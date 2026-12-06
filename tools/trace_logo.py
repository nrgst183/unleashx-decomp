#!/usr/bin/env python3
"""Traces the original UnleashX logo (UXSplash.jpg, 640x480) into an SVG.
The lettering is traced (marching squares on a smoothed, 4x enlarged copy,
simplified and fitted with curves where the outline is smooth, sharp
corners kept sharp); the panels and triangles are drawn as the geometry
they are, measured from the original. Colors, rims, glows and the
lettering's inset bevel (an SVG filter) are matched to the original,
measured across its edges. Coordinates are the original's pixels.

  python tools/trace_logo.py <UXSplash.jpg> [out.svg]

assets/logo/unleashx_logo_1920x1080.png is this SVG rendered (in a browser)
at the original's size in the picture, 232 of 480 lines, centered on black.

Needs Pillow and numpy.
"""
import argparse
import math
import os

import numpy as np
from PIL import Image, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

CROP = (44, 118, 598, 350)    # the logo in the 640x480 original, with a margin
SCALE = 4                     # traced at this many times the original's size


# ---- regions ------------------------------------------------------------------

def load(path, blur=0.6):
    image = Image.open(path).convert('RGB').crop(CROP)
    if blur > 0:
        image = image.filter(ImageFilter.GaussianBlur(blur))      # the JPEG's blocking
    big = image.resize((image.width * SCALE, image.height * SCALE), Image.LANCZOS)
    return image, np.asarray(big).astype(np.float32)


def clean(mask, close=2, open_=2):
    """Fills pinholes and drops specks (in enlarged pixels)."""
    m = Image.fromarray((mask * 255).astype(np.uint8))
    for _ in range(close):
        m = m.filter(ImageFilter.MaxFilter(5))
    for _ in range(close + open_):
        m = m.filter(ImageFilter.MinFilter(5))
    for _ in range(open_):
        m = m.filter(ImageFilter.MaxFilter(5))
    m = m.filter(ImageFilter.GaussianBlur(1.5))
    return np.asarray(m).astype(np.float32) / 255.0


def regions(a, letter_threshold=120):
    r, g, b = a[..., 0], a[..., 1], a[..., 2]
    lum = a.max(axis=2)
    spread = a.max(axis=2) - a.min(axis=2)
    h, w = lum.shape
    x = np.tile(np.arange(w)[None, :], (h, 1)) / SCALE + CROP[0]   # original pixels
    y = np.tile(np.arange(h)[:, None], (1, w)) / SCALE + CROP[1]

    green = (g > 120) & (g > b + 50) & (g >= r) & (y < 200)
    yellow = (r > 200) & (g > 190) & (b < 200) & (y > 280) & (x > 420) & (x < 500)
    khaki = (r > 90) & (r > b + 35) & (x > 490) & ~yellow & ~green
    letters = (lum > letter_threshold) & (spread < 40) & (x < 370) & (x > 100) & (y > 185) & (y < 290)
    panel = (lum > 11) & (x < 430) & ~letters
    panel = panel | letters                                          # the letters sit on the panel
    return {
        'panel': clean(panel, 2, 3),
        'khaki': clean(khaki, 2, 2),
        'green': clean(green, 1, 1),
        'yellow': clean(yellow, 1, 1),
        'letters': clean(letters, 1, 0),
    }


# ---- tracing ------------------------------------------------------------------

def contours(field, level=0.5):
    """Closed outlines of field >= level (marching squares), as lists of
    (x, y) in enlarged pixels. Outer outlines and holes both come out;
    the SVG's even-odd fill sorts them."""
    f = np.pad(field, 1)
    tl, tr, br, bl = f[:-1, :-1], f[:-1, 1:], f[1:, 1:], f[1:, :-1]
    case = ((tl >= level) * 8 + (tr >= level) * 4 + (br >= level) * 2 + (bl >= level) * 1).astype(np.int32)

    def lerp(v0, v1):
        d = v1 - v0
        return np.where(np.abs(d) < 1e-6, 0.5, (level - v0) / np.where(np.abs(d) < 1e-6, 1, d))

    # The crossing on each edge of each cell: top, right, bottom, left.
    top = lerp(tl, tr)
    right = lerp(tr, br)
    bottom = lerp(bl, br)
    left = lerp(tl, bl)
    # Segments per case (edge from, edge to), oriented with the inside on the left.
    table = {
        1: [(3, 2)], 2: [(2, 1)], 3: [(3, 1)], 4: [(1, 0)], 5: [(3, 0), (1, 2)], 6: [(2, 0)], 7: [(3, 0)],
        8: [(0, 3)], 9: [(0, 2)], 10: [(0, 1), (2, 3)], 11: [(0, 1)], 12: [(1, 3)], 13: [(1, 2)], 14: [(2, 3)],
    }
    links = {}
    ys, xs = np.nonzero((case != 0) & (case != 15))
    for cy, cx in zip(ys.tolist(), xs.tolist()):
        c = int(case[cy, cx])
        pts = {
            0: (cx + float(top[cy, cx]), cy),
            1: (cx + 1, cy + float(right[cy, cx])),
            2: (cx + float(bottom[cy, cx]), cy + 1),
            3: (cx, cy + float(left[cy, cx])),
        }
        keys = {0: ('h', cy, cx), 1: ('v', cy, cx + 1), 2: ('h', cy + 1, cx), 3: ('v', cy, cx)}
        for e0, e1 in table[c]:
            links[keys[e0]] = (keys[e1], pts[e0])
    loops = []
    seen = set()
    for start in list(links):
        if start in seen:
            continue
        loop = []
        key = start
        while key in links and key not in seen:
            seen.add(key)
            nxt, p = links[key]
            loop.append((p[0] - 1, p[1] - 1))     # (the padding)
            key = nxt
        if len(loop) > 12:
            loops.append(loop)
    return loops


def simplify(points, tolerance):
    """Douglas-Peucker on a closed outline."""
    pts = np.array(points)
    # Split at the two farthest-apart points, so each half is an open line.
    i0 = 0
    d = ((pts - pts[i0]) ** 2).sum(axis=1)
    i1 = int(d.argmax())
    def dp(seg):
        if len(seg) < 3:
            return seg.tolist()
        a, b = seg[0], seg[-1]
        ab = b - a
        n = math.hypot(ab[0], ab[1]) or 1.0
        dist = np.abs(ab[0] * (seg[:, 1] - a[1]) - ab[1] * (seg[:, 0] - a[0])) / n
        k = int(dist.argmax())
        if dist[k] <= tolerance:
            return [a.tolist(), b.tolist()]
        left = dp(seg[:k + 1])
        return left[:-1] + dp(seg[k:])
    first = dp(np.vstack([pts[i0:i1 + 1]]))
    second = dp(np.vstack([pts[i1:], pts[:1]]))
    return first[:-1] + second[:-1]


def path_data(points, scale, corner_degrees=55):
    """An SVG path: straight across sharp corners, curves (Catmull-Rom as
    cubic Beziers) through smooth runs."""
    n = len(points)
    p = [(x / scale + CROP[0], y / scale + CROP[1]) for x, y in points]   # (the original's pixels)

    def turn(i):
        ax, ay = p[i][0] - p[i - 1][0], p[i][1] - p[i - 1][1]
        bx, by = p[(i + 1) % n][0] - p[i][0], p[(i + 1) % n][1] - p[i][1]
        la, lb = math.hypot(ax, ay), math.hypot(bx, by)
        if la == 0 or lb == 0:
            return 0
        c = max(-1.0, min(1.0, (ax * bx + ay * by) / (la * lb)))
        return math.degrees(math.acos(c))

    corner = [turn(i) > corner_degrees for i in range(n)]
    out = ['M%.2f %.2f' % p[0]]
    for i in range(n):
        j = (i + 1) % n
        p0, p1, p2, p3 = p[i - 1], p[i], p[j], p[(i + 2) % n]
        seg_len = math.hypot(p2[0] - p1[0], p2[1] - p1[1])
        # Straight segments: either end a corner, or long (a flat side).
        if corner[i] or corner[j] or seg_len > 18:
            out.append('L%.2f %.2f' % p2)
        else:
            # (Handles no longer than a third of the segment: a long side
            # next to a short curve would otherwise overshoot into a spike.)
            def handle(dx, dy):
                n = math.hypot(dx, dy) / 6
                cap = seg_len / 3
                k = 1.0 if n <= cap or n == 0 else cap / n
                return dx / 6 * k, dy / 6 * k
            h1 = handle(p2[0] - p0[0], p2[1] - p0[1])
            h2 = handle(p3[0] - p1[0], p3[1] - p1[1])
            c1 = (p1[0] + h1[0], p1[1] + h1[1])
            c2 = (p2[0] - h2[0], p2[1] - h2[1])
            out.append('C%.2f %.2f %.2f %.2f %.2f %.2f' % (c1 + c2 + p2))
    out.append('Z')
    return ' '.join(out)


# ---- the geometric parts ----------------------------------------------------
#
# The panels and triangles are plain geometry, measured from the original
# (in its pixels) and then tuned against it render by render. Traced, the
# JPEG's noise made their straight edges ragged. Only the lettering keeps
# its traced outline.

P = {
    # the band
    'top': 130.3989, 'bottom': 344.9043,
    # the dark panel: its left edge and corners; its X edge (a lip at the
    # top, an upright stretch, then a slope to the point and back)
    'left': 56.2632, 'r_left': 26.3247, 'lip': 379.6994, 'upright': 372.6551, 'slope': 0.6657,
    'tip_x': 425.5175, 'tip_y': 239.6336,
    # the khaki panel mirrors that edge about x = axis; its right end
    'axis': 461.2489, 'right': 584.6395, 'r_right': 28.3903,
    # the triangles (their sides slope the same either way)
    'green_top': 130.4578, 'green_apex': 179.1827, 'green_x': 460.933,
    'yellow_apex': 298.447, 'yellow_base': 340.2389, 'yellow_x': 461.0648, 'tri_slope': 0.5674,
}


def f(v):
    return ('%.2f' % v).rstrip('0').rstrip('.')


def x_edge(P, mirror=False):
    """The dark panel's X edge from top to bottom (or the khaki's, mirrored),
    as path commands starting at its top end."""
    t, b, up, s = P['top'], P['bottom'], P['upright'], P['slope']
    tx, ty = P['tip_x'], P['tip_y']
    jx = up + 3.6                                   # where the rounding meets the slope
    jt = ty - (tx - jx) / s
    jb = ty + (tx - jx) / s
    pts = [
        ('M', [(P['lip'], t)]),
        ('C', [(P['lip'] + 1, t + 5.5), (up + 1.5, t + 9), (up, t + 16.5)]),
        ('L', [(up, jt - 16)]),
        ('C', [(up, jt - 8), (up + 0.7, jt - 4.5), (jx, jt)]),
        ('L', [(tx, ty)]),
        ('L', [(jx, jb)]),
        ('C', [(up + 0.7, jb + 4.5), (up, jb + 8), (up, jb + 16)]),
        ('L', [(up, b - 11.5)]),
        ('C', [(up, b - 5.5), (up + 2.5, b - 2.5), (up + 4, b)]),
    ]
    if mirror:
        m = 2 * P['axis']
        pts = [(c, [(m - x, y) for x, y in xy]) for c, xy in pts]
    return ' '.join(c + ' '.join('%s %s' % (f(x), f(y)) for x, y in xy) for c, xy in pts)


def reverse_x_edge(P, mirror):
    """The same edge, bottom to top (for closing the khaki panel)."""
    t, b, up, s = P['top'], P['bottom'], P['upright'], P['slope']
    tx, ty = P['tip_x'], P['tip_y']
    jx = up + 3.6
    jt = ty - (tx - jx) / s
    jb = ty + (tx - jx) / s
    pts = [
        ('L', [(up + 4, b)]),
        ('C', [(up + 2.5, b - 2.5), (up, b - 5.5), (up, b - 11.5)]),
        ('L', [(up, jb + 16)]),
        ('C', [(up, jb + 8), (up + 0.7, jb + 4.5), (jx, jb)]),
        ('L', [(tx, ty)]),
        ('L', [(jx, jt)]),
        ('C', [(up + 0.7, jt - 4.5), (up, jt - 8), (up, jt - 16)]),
        ('L', [(up, t + 16.5)]),
        ('C', [(up + 1.5, t + 9), (P['lip'] + 1, t + 5.5), (P['lip'], t)]),
    ]
    m = 2 * P['axis']
    pts = [(c, [((m - x) if mirror else x, y) for x, y in xy]) for c, xy in pts]
    return ' '.join(c + ' '.join('%s %s' % (f(x), f(y)) for x, y in xy) for c, xy in pts)


def shapes(P):
    t, b, l, r = P['top'], P['bottom'], P['left'], P['r_left']
    R, rr = P['right'], P['r_right']
    panel = (x_edge(P) + ' L%s %s A%s %s 0 0 1 %s %s L%s %s A%s %s 0 0 1 %s %s Z' % (
        f(l + r), f(b), f(r), f(r), f(l), f(b - r), f(l), f(t + r), f(r), f(r), f(l + r), f(t)))
    # (x_edge starts at the lip; the panel's top edge closes back to it.)
    m = 2 * P['axis']
    khaki = ('M%s %s L%s %s A%s %s 0 0 1 %s %s L%s %s A%s %s 0 0 1 %s %s ' % (
        f(m - P['lip']), f(t), f(R - rr), f(t), f(rr), f(rr), f(R), f(t + rr), f(R), f(b - rr), f(rr), f(rr),
        f(R - rr), f(b)) + reverse_x_edge(P, True) + ' Z')
    gs, ys = P['tri_slope'], P['tri_slope']
    gw = (P['green_apex'] - P['green_top']) * gs
    yw = (P['yellow_base'] - P['yellow_apex']) * ys
    def bottom_line(d):
        return 'M%s %s A%s %s 0 0 0 %s %s L%s %s' % (
            f(l + d), f(b - r), f(r - d), f(r - d), f(l + r), f(b - d), f(P['upright'] + 2), f(b - d))

    return {
        'panel': panel,
        'panel_x_edge': x_edge(P),
        'panel_left_edge': 'M%s %s L%s %s A%s %s 0 0 0 %s %s L%s %s A%s %s 0 0 0 %s %s L%s %s' % (
            f(l + r + 22), f(t), f(l + r), f(t), f(r), f(r), f(l), f(t + r), f(l), f(b - r), f(r), f(r),
            f(l + r), f(b), f(l + r + 22), f(b)),
        'khaki': khaki,
        'khaki_x_edge': x_edge(P, True),
        'khaki_right_edge': 'M%s %s A%s %s 0 0 1 %s %s L%s %s A%s %s 0 0 1 %s %s' % (
            f(R - rr), f(t), f(rr), f(rr), f(R), f(t + rr), f(R), f(b - rr), f(rr), f(rr), f(R - rr), f(b)),
        'khaki_outer_edge': 'M%s %s L%s %s A%s %s 0 0 1 %s %s L%s %s A%s %s 0 0 1 %s %s L%s %s' % (
            f(m - P['lip']), f(t), f(R - rr), f(t), f(rr), f(rr), f(R), f(t + rr), f(R), f(b - rr), f(rr), f(rr),
            f(R - rr), f(b), f(m - P['upright'] - 4), f(b)),
        'green': 'M%s %s L%s %s L%s %s Z' % (f(P['green_x'] - gw), f(P['green_top']), f(P['green_x'] + gw),
                                           f(P['green_top']), f(P['green_x']), f(P['green_apex'])),
        'green_top_edge': 'M%s %s L%s %s' % (f(P['green_x'] - gw - 2), f(P['green_top']), f(P['green_x'] + gw + 2),
                                             f(P['green_top'])),
        'yellow': 'M%s %s L%s %s L%s %s Z' % (f(P['yellow_x']), f(P['yellow_apex']), f(P['yellow_x'] + yw),
                                            f(P['yellow_base']), f(P['yellow_x'] - yw), f(P['yellow_base'])),
        'panel_bottom_groove': 'M%s %s L%s %s' % (f(l + r), f(b - 4.4), f(P['upright'] + 2), f(b - 4.4)),
        'khaki_corner': 'M%s %s L%s %s A%s %s 0 0 1 %s %s L%s %s' % (
            f(R), f(b - rr - 10), f(R), f(b - rr), f(rr), f(rr), f(R - rr), f(b), f(R - rr - 12), f(b)),
        # (round the lower-left corner and on along the bottom)
        'panel_bottom_lip': bottom_line(3.0),
        # (the thin dark line between the lip and the rim)
        'panel_bottom_sep': bottom_line(1.75),
        # (the gold panel's lower-right corner, for the highlight's fade)
        'khaki_corner_at': (R, b, rr),
    }


# ---- output -------------------------------------------------------------------

# The lettering's bevel, as the original's (measured across its edges):
# inside, a soft shade under the top edge, a thin light round the rest
# (most at the bottom and right); outside, a light above and a little to
# the left, and a faint dark below.
def inset_filter(S):
    """The lettering's bevel filter (see above), from S's 'in_' settings."""
    return (
        '<filter id="inset" x="-5%" y="-10%" width="110%" height="120%" color-interpolation-filters="sRGB">'
        # outside: a light above (and a little to the left)
        '<feOffset in="SourceAlpha" dx="{in_glow_dx}" dy="{in_glow_dy}" result="ul"/>'
        '<feGaussianBlur in="ul" stdDeviation="{in_glow_blur}" result="ulBlur"/>'
        '<feComposite in="ulBlur" in2="SourceAlpha" operator="out" result="glowArea"/>'
        '<feFlood flood-color="{in_glow}" flood-opacity="{in_glow_op}"/>'
        '<feComposite in2="glowArea" operator="in" result="glow"/>'
        # outside: a faint dark below
        '<feOffset in="SourceAlpha" dx="{in_dark_dx}" dy="{in_dark_dy}" result="dr"/>'
        '<feComposite in="dr" in2="SourceAlpha" operator="out" result="darkArea"/>'
        '<feFlood flood-color="#000" flood-opacity="{in_dark_op}"/>'
        '<feComposite in2="darkArea" operator="in" result="dark"/>'
        # outside: a crisp dark outline hugging the edge
        '<feMorphology in="SourceAlpha" operator="dilate" radius="{in_ring_r}" result="grown"/>'
        '<feComposite in="grown" in2="SourceAlpha" operator="out" result="ringArea"/>'
        '<feFlood flood-color="#000" flood-opacity="{in_ring_op}"/>'
        '<feComposite in2="ringArea" operator="in" result="ring"/>'
        # inside: a thin light round the edge
        '<feMorphology in="SourceAlpha" operator="erode" radius="{in_rim_r}" result="inner"/>'
        '<feComposite in="SourceAlpha" in2="inner" operator="out" result="rimArea"/>'
        '<feFlood flood-color="#fff" flood-opacity="{in_rim_op}"/>'
        '<feComposite in2="rimArea" operator="in" result="rim"/>'
        # inside: a little more light along the right edge
        '<feOffset in="SourceAlpha" dx="{in_right_dx}" dy="0" result="left"/>'
        '<feComposite in="SourceAlpha" in2="left" operator="out" result="rightArea"/>'
        '<feFlood flood-color="#fff" flood-opacity="{in_right_op}"/>'
        '<feComposite in2="rightArea" operator="in" result="rightLight"/>'
        # inside: a soft gray shade down the left edge of each stroke
        '<feOffset in="SourceAlpha" dx="{in_left_dx}" dy="0" result="right"/>'
        '<feGaussianBlur in="right" stdDeviation="{in_left_blur}" result="rightBlur"/>'
        '<feComposite in="SourceAlpha" in2="rightBlur" operator="out" result="leftArea"/>'
        '<feFlood flood-color="{in_left}" flood-opacity="{in_left_op}"/>'
        '<feComposite in2="leftArea" operator="in" result="leftShade"/>'
        '<feOffset in="SourceAlpha" dx="{in_leftlight_dx}" dy="0" result="right2"/>'
        '<feComposite in="SourceAlpha" in2="right2" operator="out" result="leftEdge"/>'
        '<feFlood flood-color="#fff" flood-opacity="{in_leftlight_op}"/>'
        '<feComposite in2="leftEdge" operator="in" result="leftLight"/>'
        # inside: a soft shade under the top edge
        '<feOffset in="SourceAlpha" dx="0" dy="{in_top_dy}" result="down"/>'
        '<feGaussianBlur in="down" stdDeviation="{in_top_blur}" result="downBlur"/>'
        '<feComposite in="SourceAlpha" in2="downBlur" operator="out" result="topArea"/>'
        '<feFlood flood-color="{in_top}" flood-opacity="{in_top_op}"/>'
        '<feComposite in2="topArea" operator="in" result="topShade"/>'
        # inside: light over the bottom edge
        '<feOffset in="SourceAlpha" dx="0" dy="{in_bottom_dy}" result="up"/>'
        '<feComposite in="SourceAlpha" in2="up" operator="out" result="bottomArea"/>'
        '<feFlood flood-color="#fff" flood-opacity="{in_bottom_op}"/>'
        '<feComposite in2="bottomArea" operator="in" result="bottomLight"/>'
        '<feMerge result="face"><feMergeNode in="SourceGraphic"/><feMergeNode in="rim"/>'
        '<feMergeNode in="rightLight"/><feMergeNode in="leftShade"/><feMergeNode in="leftLight"/><feMergeNode in="topShade"/><feMergeNode in="bottomLight"/></feMerge>'
        '<feComposite in="face" in2="SourceAlpha" operator="in" result="faceClipped"/>'
        '<feMerge><feMergeNode in="glow"/><feMergeNode in="dark"/><feMergeNode in="ring"/>'
        '<feMergeNode in="faceClipped"/></feMerge>'
        '</filter>').format(**{k: (f(v) if isinstance(v, float) else v) for k, v in S.items()})

S = {
    # the dark panel
    'panel': '#151519',
    'panel_rim': '#77777b', 'panel_rim_w': 2.3608, 'panel_rim_blur': 0.4,
    'panel_glow_left_w': 28.0, 'panel_glow_left_op': 1.0,
    'panel_glow_x': '#3c3b3e', 'panel_glow_x_w': 18.0, 'panel_glow_x_op': 0.9,
    'panel_groove': '#000006', 'panel_groove_op': 0.9277, 'panel_groove_w': 0.9566,
    # the khaki panel
    'khaki': '#8e824a',
    'khaki_glow_x': '#aba16a', 'khaki_glow_x_w': 4.5, 'khaki_glow_x_op': 0.7169,
    'khaki_glow_r': '#a49562', 'khaki_glow_r_w': 22.0541, 'khaki_glow_r_op': 0.85,
    'khaki_rim': '#b29966', 'khaki_rim_w': 3.6989,
    'khaki_edge_light': '#cfc590', 'khaki_edge_light_w': 2.8107, 'edge_line_blur': 0.15,
    'khaki_line': '#857b4a', 'khaki_line_w': 2.4328,
    # the panels' rounded edges (a lit bevel)
    'bv_blur': 1.1023, 'bv_scale': 2.4, 'bv_dc': 1.0904, 'bv_az': 260.7404, 'bv_el': 60.1555,
    'bv_sc': 0.7168, 'bv_se': 12.101, 'bv_shine': 0.8,
    # the triangles
    'green': '#a3b148', 'green_hi': '#b0be55', 'green_rim': '#ccd4a2', 'green_rim_w': 1.6, 'green_rim_out': 0.6, 'green_rim_out_op': 0.8, 'green_top_rim_w': 0.55,
    'yellow': '#ffff77', 'yellow_rim': '#ffffc0', 'yellow_rim_w': 2.0,
    # the lettering, and its bevel
    'letters': '#eeeeeb',
    'in_glow_dx': -0.3, 'in_glow_dy': -2.6, 'in_glow_blur': 0.375, 'in_glow': '#7d7c8a', 'in_glow_op': 0.6,
    'in_dark_dx': 0.4, 'in_dark_dy': 1.0, 'in_dark_op': 0.0,
    'in_rim_r': 0.75, 'in_rim_op': 0.0093,
    'in_right_dx': -1.61, 'in_right_op': 0.75,
    'in_top_dy': 4.0, 'in_top_blur': 1.2, 'in_top': '#675e63', 'in_top_op': 0.65,
    'in_bottom_dy': -1.8, 'in_bottom_op': 0.4,
    'in_left_dx': 1.6, 'in_left_blur': 0.45, 'in_left': '#8e8e92', 'in_left_op': 0.55,
    'in_leftlight_dx': 0.7, 'in_leftlight_op': 0.75,
    'in_ring_r': 0.9, 'in_ring_op': 0.5,
    # every edge's metal lip: the light line on the edge (the rims above)
    # with a thin dark line just inside it
    'panel_dark': '#111c15', 'panel_dark_w': 0.5922, 'panel_dark_op': 0.7,
    'khaki_dark': '#63553d', 'khaki_dark_w': 0.67, 'khaki_dark_op': 0.6,
    'green_dark': '#2a2e08', 'green_dark_w': 0.9, 'green_dark_op': 0.9, 'green_dark_dx': 0.0, 'green_dark_dy': 0.0,
    'yellow_dark': '#4a420e', 'yellow_dark_w': 0.45, 'yellow_dark_op': 1.0, 'yellow_dark_dx': 0.0, 'yellow_dark_dy': -1.2,
    # the dark panel's metal lip: a bright line along the bottom, a lit roll on the left
    'panel_lip': '#c0c0c0', 'panel_lip_w': 1.6, 'panel_lip_op': 0.95,
    'panel_left_lip_w': 4.0, 'panel_left_lip_op': 0.2,
    # the X edge's bright line (dark panel), the gold panel's lower-right corner
    'panel_x_light': '#c6c6c6', 'panel_x_light_w': 4.0, 'panel_x_light_op': 1.0,
    'khaki_corner_light': '#f6f4ea', 'khaki_corner_light_w': 2.6, 'khaki_corner_light_op': 1.0,
    # (where the X edge's lines stop and start again: below the top, above the tip)
    'x_line_gap_top': 22.0, 'x_line_gap_tip': 3.0,
    'panel_sep': '#050507', 'panel_sep_w': 0.9, 'panel_sep_op': 0.8,
    'yellow_base_band': '#fffa8c', 'yellow_base_dark': '#686508', 'yellow_base_light': '#f1f0b8',
}


def bevel_filter(S, width, height):
    """The panels' rounded edges: the shape's edge blurred into a rounded
    height, lit by a distant light (soft shading on the slopes, a highlight
    where the roll of the edge catches it). The flat face is left as it is."""
    import math
    flat = S['bv_dc'] * math.sin(math.radians(S['bv_el']))
    # (The highlight a flat face gets, taken off so only the edges shine:
    # the half-way vector between the light and the viewer, against straight up.)
    half = math.radians((90 - S['bv_el']) / 2.0)
    flat_shine = min(0.99, S['bv_sc'] * math.cos(half) ** S['bv_se'])
    return (
        '<filter id="bevel" filterUnits="userSpaceOnUse" x="%d" y="%d" width="%d" height="%d" '
        'color-interpolation-filters="sRGB">'
        '<feGaussianBlur in="SourceAlpha" stdDeviation="%s" result="height"/>'
        '<feDiffuseLighting in="height" surfaceScale="%s" diffuseConstant="%s" lighting-color="#fff" result="shade">'
        '<feDistantLight azimuth="%s" elevation="%s"/></feDiffuseLighting>'
        '<feSpecularLighting in="height" surfaceScale="%s" specularConstant="%s" specularExponent="%s" '
        'lighting-color="#fff" result="shine"><feDistantLight azimuth="%s" elevation="%s"/></feSpecularLighting>'
        '<feComposite in="SourceGraphic" in2="shade" operator="arithmetic" k1="%s" k2="0" k3="0" k4="0" result="lit"/>'
        '<feComponentTransfer in="shine" result="edgeShine"><feFuncR type="linear" slope="1" intercept="-%s"/>'
        '<feFuncG type="linear" slope="1" intercept="-%s"/><feFuncB type="linear" slope="1" intercept="-%s"/>'
        '<feFuncA type="linear" slope="1" intercept="-%s"/></feComponentTransfer>'
        '<feComposite in="edgeShine" in2="SourceAlpha" operator="in" result="shineIn"/>'
        '<feComposite in="lit" in2="shineIn" operator="arithmetic" k1="0" k2="1" k3="%s" k4="0" result="both"/>'
        '<feComposite in="both" in2="SourceAlpha" operator="in"/>'
        '</filter>') % (CROP[0], CROP[1], width, height, f(S['bv_blur']), f(S['bv_scale']), f(S['bv_dc']),
                        f(S['bv_az']), f(S['bv_el']), f(S['bv_scale']), f(S['bv_sc']), f(S['bv_se']),
                        f(S['bv_az']), f(S['bv_el']), f(1.0 / flat), f(round(flat_shine, 4)), f(round(flat_shine, 4)),
                        f(round(flat_shine, 4)), f(round(flat_shine, 4)), f(S['bv_shine']))


def dark_line(path, S, name):
    """The thin dark line just inside a shape's light rim (drawn under the
    rim, inside the shape's clip): a stroke as wide as the rim plus the
    line on each side, so the line shows past the rim's inner edge.
    A '<name>_dark_dx/_dy' shift makes it directional: the line moves in
    from the edges it shifts away from and off the ones it shifts toward."""
    return ('<path d="%s" fill="none" stroke="%s" stroke-width="%s" opacity="%s" filter="url(#crisp)" '
            'transform="translate(%s %s)"/>') % (
        path, S[name + '_dark'], f(S[name + '_rim_w'] + 2 * S[name + '_dark_w']), f(S[name + '_dark_op']),
        f(S.get(name + '_dark_dx', 0.0)), f(S.get(name + '_dark_dy', 0.0)))


def yellow_base(P, S):
    """The yellow triangle's bottom edge lines (see build_svg)."""
    yb, yx = P['yellow_base'], P['yellow_x']
    yw = (yb - P['yellow_apex']) * P['tri_slope']
    out = []
    for dy, w, color, shrink in ((-1.6, 1.8, S['yellow_base_band'], 1.2), (0.8, 1.6, S['yellow_base_dark'], -0.4),
                                 (2.3, 1.2, S['yellow_base_light'], -1.0)):
        # (the inner band stays inside the slanted sides; the lines below run a bit past the corners)
        out.append('<path d="M%s %s L%s %s" stroke="%s" stroke-width="%s" filter="url(#crisp)"/>' % (
            f(yx - yw + shrink - dy * P['tri_slope']), f(yb + dy), f(yx + yw - shrink + dy * P['tri_slope']),
            f(yb + dy), color, f(w)))
    return ''.join(out)


def green_edges(P, S):
    """The green triangle's rim and the dark lines down its slanted sides."""
    import math
    top, apex, x = P['green_top'], P['green_apex'], P['green_x']
    gw = (apex - top) * P['tri_slope']
    A, B, C = (x - gw, top), (x + gw, top), (x, apex)
    side = 'M%s %s L%s %s L%s %s' % (f(A[0]), f(A[1]), f(C[0]), f(C[1]), f(B[0]), f(B[1]))
    # The dark lines: the sides moved in by the rim's width plus half the
    # line's (the triangle shrunk about its incenter), run on past the top.
    a, b, c = math.dist(B, C), math.dist(C, A), math.dist(A, B)
    per = a + b + c
    ix, iy = (a * A[0] + b * B[0] + c * C[0]) / per, (a * A[1] + b * B[1] + c * C[1]) / per
    r = 2 * (gw * (apex - top)) / per
    k = (r - (S['green_rim_w'] / 2 + S['green_dark_w'] / 2)) / r
    A2, B2, C2 = [(ix + k * (px - ix), iy + k * (py - iy)) for px, py in (A, B, C)]

    def past(p, q):                                   # p, moved on away from q
        d = math.dist(p, q)
        return (p[0] + (p[0] - q[0]) * 4 / d, p[1] + (p[1] - q[1]) * 4 / d)

    A3, B3 = past(A2, C2), past(B2, C2)
    return (
        '<g clip-path="url(#greenClip)">'
        '<path d="M%s %s L%s %s L%s %s" fill="none" stroke="%s" stroke-width="%s" opacity="%s"/>'
        '<path d="%s" fill="none" stroke="%s" stroke-width="%s"/>'
        '<path d="%s Z" fill="none" stroke="%s" stroke-width="%s"/></g>'
        '<clipPath id="greenSides"><rect x="%s" y="%s" width="%s" height="%s"/></clipPath>'
        '<path d="%s" fill="none" stroke="%s" stroke-width="%s" stroke-linejoin="round" opacity="%s" '
        'clip-path="url(#greenSides)"/>') % (
        f(A3[0]), f(A3[1]), f(C2[0]), f(C2[1]), f(B3[0]), f(B3[1]), S['green_dark'], f(S['green_dark_w']),
        f(S['green_dark_op']),
        side, S['green_rim'], f(S['green_rim_w']),
        side, S['green_rim'], f(2 * S['green_top_rim_w']),
        f(x - 40), f(top), f(80), f(apex - top + 10),
        side, S['green_rim'], f(S['green_rim_out'] * 2), f(S['green_rim_out_op']))


def build_svg(P, S, letters, width=554, height=232):
    g = shapes(P)
    S = dict(S)
    filters = (
        # (Each blur may spread over the whole picture: a region round the
        # shape alone cut wide glows off in straight lines.)
        '<filter id="softRim" filterUnits="userSpaceOnUse" x="%d" y="%d" width="%d" height="%d">'
        '<feGaussianBlur stdDeviation="%s"/></filter>'
        '<filter id="soft4" filterUnits="userSpaceOnUse" x="%d" y="%d" width="%d" height="%d">'
        '<feGaussianBlur stdDeviation="4"/></filter>'
        '<filter id="soft6" filterUnits="userSpaceOnUse" x="%d" y="%d" width="%d" height="%d">'
        '<feGaussianBlur stdDeviation="6"/></filter>'
        '<filter id="crisp" filterUnits="userSpaceOnUse" x="%d" y="%d" width="%d" height="%d">'
        '<feGaussianBlur stdDeviation="%s"/></filter>'
        % (CROP[0], CROP[1], width, height, f(S['panel_rim_blur']), CROP[0], CROP[1], width, height,
           CROP[0], CROP[1], width, height, CROP[0], CROP[1], width, height, f(S['edge_line_blur'])))
    filters += bevel_filter(S, width, height)
    body = [
        # The dark panel: flat, a thin light line along its edge, a faint
        # glow along its left side and its X edge, a dark line inside its
        # bottom edge.
        '<clipPath id="panelClip"><path d="%s"/></clipPath>' % g['panel'],
        '<g filter="url(#bevel)">',
        '<path d="%s" fill="%s"/>' % (g['panel'], S['panel']),
        # (The left side's glow, as measured from the original: brightest
        # a few pixels in, gone some 28 in.)
        '<linearGradient id="leftGlow" gradientUnits="userSpaceOnUse" x1="%s" y1="0" x2="%s" y2="0">'
        '<stop offset="0" stop-color="#3c3c40"/><stop offset="0.12" stop-color="#38383c"/>'
        '<stop offset="0.3" stop-color="#2e2e32"/><stop offset="0.5" stop-color="#252529"/>'
        '<stop offset="0.75" stop-color="#1c1c20"/><stop offset="1" stop-color="%s"/></linearGradient>' % (f(P['left']), f(P['left'] + S['panel_glow_left_w']),
                                                                 S['panel']),
        # (The X edge's lines stop down its upper diagonal: in the original
        # only the top notch and, from the tip, the lower diagonal have them;
        # the upper diagonal just fades softly to the edge.)
        '<mask id="xUpper" maskUnits="userSpaceOnUse" x="%d" y="%d" width="%d" height="%d">'
        '<rect x="%d" y="%d" width="%d" height="%d" fill="#fff"/>'
        '<path d="M%s %s L%s %s L%s %s L%s %s Z" fill="#000" filter="url(#soft4)"/></mask>' % (
            CROP[0], CROP[1], width, height, CROP[0], CROP[1], width, height,
            f(P['upright'] - 8), f(P['top'] + S['x_line_gap_top']), f(P['tip_x'] + 12), f(P['top'] + S['x_line_gap_top']),
            f(P['tip_x'] + 12), f(P['tip_y'] - S['x_line_gap_tip']), f(P['upright'] - 8), f(P['tip_y'] - S['x_line_gap_tip'])),
        '<g clip-path="url(#panelClip)">'
        '<rect x="%s" y="%s" width="%s" height="%s" fill="url(#leftGlow)" opacity="%s"/>'
        '<path d="%s" fill="none" stroke="%s" stroke-width="%s" filter="url(#soft6)" opacity="%s"/>'
        '<g mask="url(#xUpper)">%s'
        '<path d="%s" fill="none" stroke="%s" stroke-width="%s" filter="url(#crisp)"/></g>'
        '<path d="%s" fill="none" stroke="%s" stroke-width="%s" opacity="%s"/>'
        '</g>' % (f(P['left']), f(P['top']), f(S['panel_glow_left_w']), f(P['bottom'] - P['top']), f(S['panel_glow_left_op']),
                  g['panel_x_edge'], S['panel_glow_x'], f(S['panel_glow_x_w']), f(S['panel_glow_x_op']),
                  dark_line(g['panel'], S, 'panel'),
                  g['panel'], S['panel_rim'], f(S['panel_rim_w']),
                  g['panel_bottom_groove'], S['panel_groove'], f(S['panel_groove_w']), f(S['panel_groove_op'])),
        # The metal lip: a bright line along the bottom, a lit roll down the
        # left (soft, so it blends in), a bright line on the X edge.
        # (the left roll fades out along the top and bottom, no hard ends)
        '<linearGradient id="leftLip" gradientUnits="userSpaceOnUse" x1="%s" y1="0" x2="%s" y2="0">'
        '<stop offset="0.45" stop-color="%s"/><stop offset="1" stop-color="%s" stop-opacity="0"/></linearGradient>'
        '<linearGradient id="bottomLip" gradientUnits="userSpaceOnUse" x1="%s" y1="0" x2="%s" y2="0">'
        '<stop offset="0" stop-color="%s" stop-opacity="0"/><stop offset="1" stop-color="%s"/></linearGradient>'
        % (f(P['left']), f(P['left'] + P['r_left'] + 22), S['panel_lip'], S['panel_lip'],
           f(P['left'] + P['r_left'] - 4), f(P['left'] + P['r_left'] + 24), S['panel_lip'], S['panel_lip']) +
        '<mask id="bottomFade" maskUnits="userSpaceOnUse" x="%d" y="%d" width="%d" height="%d">'
        '<rect x="%d" y="%d" width="%d" height="%d" fill="url(#bottomLipMask)"/></mask>'
        '<linearGradient id="bottomLipMask" gradientUnits="userSpaceOnUse" x1="0" y1="%s" x2="0" y2="%s">'
        '<stop offset="0" stop-color="#000"/><stop offset="1" stop-color="#fff"/></linearGradient>' % (
            CROP[0], CROP[1], width, height, CROP[0], CROP[1], width, height,
            f(P['bottom'] - P['r_left']), f(P['bottom'] - P['r_left'] * 0.35)) +
        '<g clip-path="url(#panelClip)">'
        '<path d="%s" fill="none" stroke="%s" stroke-width="%s" opacity="%s" filter="url(#crisp)" mask="url(#bottomFade)"/>'
        '<path d="%s" fill="none" stroke="%s" stroke-width="%s" opacity="%s" filter="url(#softRim)" mask="url(#bottomFade)"/>'
        '<path d="%s" fill="none" stroke="url(#leftLip)" stroke-width="%s" opacity="%s" filter="url(#softRim)"/>'
        '<path d="%s" fill="none" stroke="%s" stroke-width="%s" opacity="%s" filter="url(#crisp)" mask="url(#xUpper)"/>'
        '</g>' % (g['panel_bottom_sep'], S['panel_sep'], f(S['panel_sep_w']), f(S['panel_sep_op']),
                  g['panel_bottom_lip'], S['panel_lip'], f(S['panel_lip_w']), f(S['panel_lip_op']),
                  g['panel_left_edge'], f(S['panel_left_lip_w']), f(S['panel_left_lip_op']),
                  g['panel_x_edge'], S['panel_x_light'], f(S['panel_x_light_w']), f(S['panel_x_light_op'])),
        # The khaki panel: flat, lighter along the X edge and the right end,
        # a light rim inside, a dark line round its outer edge and a light
        # one along its X edge.
        '<clipPath id="khakiClip"><path d="%s"/></clipPath>' % g['khaki'],
        '</g>',
        '<g filter="url(#bevel)">',
        '<radialGradient id="cornerShine" gradientUnits="userSpaceOnUse" cx="%s" cy="%s" r="%s">'
        '<stop offset="0.55" stop-color="%s"/><stop offset="1" stop-color="%s" stop-opacity="0"/></radialGradient>' % (
            f(g['khaki_corner_at'][0]), f(g['khaki_corner_at'][1]), f(g['khaki_corner_at'][2] + 11),
            S['khaki_corner_light'], S['khaki_corner_light']),
        '<path d="%s" fill="%s"/>' % (g['khaki'], S['khaki']),
        '<g clip-path="url(#khakiClip)">'
        '<path d="%s" fill="none" stroke="%s" stroke-width="%s" filter="url(#soft4)" opacity="%s"/>'
        '<path d="%s" fill="none" stroke="%s" stroke-width="%s" filter="url(#soft4)" opacity="%s"/>'
        '%s'
        '<path d="%s" fill="none" stroke="%s" stroke-width="%s" filter="url(#softRim)"/>'
        '<path d="%s" fill="none" stroke="%s" stroke-width="%s"/>'
        '<path d="%s" fill="none" stroke="%s" stroke-width="%s" filter="url(#crisp)"/>'
        '<path d="%s" fill="none" stroke="%s" stroke-width="%s" opacity="%s" filter="url(#crisp)"/>'
        '<path d="%s" fill="none" stroke="%s" stroke-width="%s" filter="url(#crisp)"/>'
        '<path d="%s" fill="none" stroke="%s" stroke-width="%s" opacity="%s" filter="url(#crisp)"/>'
        '</g>' % (g['khaki_x_edge'], S['khaki_glow_x'], f(S['khaki_glow_x_w']), f(S['khaki_glow_x_op']),
                  g['khaki_right_edge'], S['khaki_glow_r'], f(S['khaki_glow_r_w']), f(S['khaki_glow_r_op']),
                  dark_line(g['khaki'], S, 'khaki'),
                  g['khaki'], S['khaki_rim'], f(S['khaki_rim_w']),
                  g['khaki_outer_edge'], S['khaki_line'], f(S['khaki_line_w']),
                  g['khaki_x_edge'], S['khaki_edge_light'], f(S['khaki_edge_light_w']),
                  g['khaki_corner'], 'url(#cornerShine)', f(S['khaki_corner_light_w'] + 4.4),
                  f(S['khaki_corner_light_op'] * 0.55),
                  g['khaki_corner'], S['khaki'], f(S['khaki_corner_light_w'] + 2.2),
                  g['khaki_corner'], 'url(#cornerShine)', f(S['khaki_corner_light_w']),
                  f(S['khaki_corner_light_op'])),
        '</g>',
        # The triangles: flat, with a light rim.
        '<clipPath id="greenClip"><path d="%s"/></clipPath>' % g['green'],
        # (a little brighter toward the upper left, like a reflection)
        '<linearGradient id="greenShine" x1="0" y1="0" x2="1" y2="1">'
        '<stop offset="0" stop-color="%s"/><stop offset="0.55" stop-color="%s"/></linearGradient>' % (
            S['green_hi'], S['green']),
        '<path d="%s" fill="url(#greenShine)"/>' % g['green'],
        # (the original's edge: a thin light rim all round, a little wider and
        # partly outside the edge down the two slanted sides, with a crisp
        # black line inside it there, running right up into the top corners)
        green_edges(P, S),
        '<clipPath id="yellowClip"><path d="%s"/></clipPath>' % g['yellow'],
        '<path d="%s" fill="%s"/>' % (g['yellow'], S['yellow']),
        '<path d="%s" fill="none" stroke="%s" stroke-width="%s" clip-path="url(#yellowClip)"/>' % (
            g['yellow'], S['yellow_rim'], f(S['yellow_rim_w'])),
        # (its bottom edge, as in the original: a paler band, a dark line on
        # the edge, a light line just below it)
        yellow_base(P, S),
        # The lettering.
        '<path d="%s" fill="%s" fill-rule="evenodd" filter="url(#inset)"/>' % (letters, S['letters']),
    ]
    return ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="%d %d %d %d" width="%d" height="%d">\n'
            '<!-- UnleashX logo, traced from the original splash (tools/trace_logo.py) -->\n'
            '<defs>%s%s</defs>\n'
            '<rect x="%d" y="%d" width="%d" height="%d" fill="#000"/>\n%s\n</svg>\n') % (
        CROP[0], CROP[1], width, height, width * 4, height * 4, inset_filter(S), filters,
        CROP[0], CROP[1], width, height, '\n'.join(body))


def letters_path(source, threshold=120, tolerance=1.3, corner=40, blur=0.3):
    """The lettering's traced outline (SVG path data)."""
    small, big = load(source, blur)
    masks = regions(big, threshold)
    loops = [simplify(l, tolerance) for l in contours(masks['letters'])]
    return ' '.join(path_data(l, SCALE, corner) for l in loops if len(l) >= 3)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('source')
    ap.add_argument('out', nargs='?', default=os.path.join(ROOT, 'assets', 'logo', 'unleashx_logo.svg'))
    args = ap.parse_args()
    svg = build_svg(P, S, letters_path(args.source))
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with open(args.out, 'w', encoding='utf-8') as fh:
        fh.write(svg)
    print('wrote', args.out, '(%d KB)' % (len(svg) // 1024))


if __name__ == '__main__':
    main()
