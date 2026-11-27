#!/usr/bin/env python3
"""Generate native-size 1-bit BW1 C++ icon bitmaps from Lucide SVGs for eFlower.

Renders each Lucide SVG (24x24 viewBox, 2.0px round-cap/join stroke) at 8x
supersampling using Pillow, downsamples with LANCZOS, and packs MSB-first 1-bit
BW1 bitmaps (set bit = ink) into src/components/icons/metalioNav.h.
Also generates a visual contact sheet PNG for verification.
"""
import math
import os
import re
import sys
import xml.etree.ElementTree as ET
from PIL import Image, ImageDraw, ImageFont

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
SVG_DIR = os.path.join(REPO_ROOT, "freeink-sdk", "libs", "assets", "Icons", "lucide", "icons")
OUT_HEADER = os.path.join(REPO_ROOT, "src", "components", "icons", "metalioNav.h")
DEFAULT_SHEET = os.path.join(
    r"C:\Users\Admin\.gemini\antigravity\brain\02d48a90-4906-4db5-b859-9a5613bff7d9\scratch",
    "eflower_icons_sheet.png",
)

SUPERSAMPLE = 8
THRESHOLD = 138  # on 0..255 coverage (0=empty, 255=ink)


# ---------------------------------------------------------------------------
# SVG path & shape geometry parser
# ---------------------------------------------------------------------------
TOKEN_RE = re.compile(r"[MmLlHhVvCcSsQqTtAaZz]|[-+]?(?:\d*\.\d+|\d+\.?)(?:[eE][-+]?\d+)?")


def _cubic_bezier(p0, p1, p2, p3, steps=24):
    pts = []
    for i in range(steps + 1):
        t = i / steps
        u = 1.0 - t
        x = u**3 * p0[0] + 3 * u**2 * t * p1[0] + 3 * u * t**2 * p2[0] + t**3 * p3[0]
        y = u**3 * p0[1] + 3 * u**2 * t * p1[1] + 3 * u * t**2 * p2[1] + t**3 * p3[1]
        pts.append((x, y))
    return pts


def _quad_bezier(p0, p1, p2, steps=18):
    pts = []
    for i in range(steps + 1):
        t = i / steps
        u = 1.0 - t
        x = u**2 * p0[0] + 2 * u * t * p1[0] + t**2 * p2[0]
        y = u**2 * p0[1] + 2 * u * t * p1[1] + t**2 * p2[1]
        pts.append((x, y))
    return pts


def _svg_arc(p0, rx, ry, phi_deg, large_arc, sweep, p1, steps=32):
    x1, y1 = p0
    x2, y2 = p1
    if x1 == x2 and y1 == y2:
        return [p0]
    rx = abs(rx)
    ry = abs(ry)
    if rx == 0 or ry == 0:
        return [p0, p1]

    phi = math.radians(phi_deg)
    cos_p = math.cos(phi)
    sin_p = math.sin(phi)
    dx2 = (x1 - x2) / 2.0
    dy2 = (y1 - y2) / 2.0
    x1p = cos_p * dx2 + sin_p * dy2
    y1p = -sin_p * dx2 + cos_p * dy2

    rx_sq = rx * rx
    ry_sq = ry * ry
    x1p_sq = x1p * x1p
    y1p_sq = y1p * y1p

    lam = x1p_sq / rx_sq + y1p_sq / ry_sq
    if lam > 1.0:
        s = math.sqrt(lam)
        rx *= s
        ry *= s
        rx_sq = rx * rx
        ry_sq = ry * ry

    num = max(0.0, rx_sq * ry_sq - rx_sq * y1p_sq - ry_sq * x1p_sq)
    den = rx_sq * y1p_sq + ry_sq * x1p_sq
    coef = math.sqrt(num / den) if den > 1e-12 else 0.0
    if large_arc == sweep:
        coef = -coef
    cxp = coef * (rx * y1p / ry)
    cyp = coef * -(ry * x1p / rx)

    cx = cos_p * cxp - sin_p * cyp + (x1 + x2) / 2.0
    cy = sin_p * cxp + cos_p * cyp + (y1 + y2) / 2.0

    def vec_angle(ux, uy, vx, vy):
        dot = ux * vx + uy * vy
        len_u = math.hypot(ux, uy)
        len_v = math.hypot(vx, vy)
        c = max(-1.0, min(1.0, dot / (len_u * len_v + 1e-12)))
        ang = math.acos(c)
        if ux * vy - uy * vx < 0:
            ang = -ang
        return ang

    ux = (x1p - cxp) / rx
    uy = (y1p - cyp) / ry
    vx = (-x1p - cxp) / rx
    vy = (-y1p - cyp) / ry

    theta1 = vec_angle(1.0, 0.0, ux, uy)
    dtheta = vec_angle(ux, uy, vx, vy)
    if not sweep and dtheta > 0:
        dtheta -= 2.0 * math.pi
    elif sweep and dtheta < 0:
        dtheta += 2.0 * math.pi

    pts = []
    for i in range(steps + 1):
        t = theta1 + dtheta * (i / steps)
        ct = math.cos(t)
        st = math.sin(t)
        x = cos_p * (rx * ct) - sin_p * (ry * st) + cx
        y = sin_p * (rx * ct) + cos_p * (ry * st) + cy
        pts.append((x, y))
    return pts


def parse_path_subpaths(d):
    tokens = TOKEN_RE.findall(d)
    idx = 0
    n = len(tokens)
    subpaths = []  # list of (points, closed)
    cur = (0.0, 0.0)
    start = (0.0, 0.0)
    cur_pts = []
    last_ctrl = None
    last_cmd = None
    cmd = None

    def is_num(tok):
        return not (len(tok) == 1 and tok.isalpha())

    def next_f():
        nonlocal idx
        v = float(tokens[idx])
        idx += 1
        return v

    while idx < n:
        if not is_num(tokens[idx]):
            cmd = tokens[idx]
            idx += 1
            if cmd in ("Z", "z"):
                if cur_pts:
                    if cur != start:
                        cur_pts.append(start)
                    subpaths.append((cur_pts, True))
                    cur_pts = []
                cur = start
                last_ctrl = None
                last_cmd = cmd
                continue
        else:
            # Implicit repeat command
            if cmd == "M":
                cmd = "L"
            elif cmd == "m":
                cmd = "l"

        rel = cmd.islower()
        c_up = cmd.upper()

        if c_up == "M":
            if cur_pts:
                subpaths.append((cur_pts, False))
                cur_pts = []
            x, y = next_f(), next_f()
            if rel:
                x += cur[0]
                y += cur[1]
            cur = (x, y)
            start = cur
            cur_pts = [cur]
            last_ctrl = None
        elif c_up == "L":
            x, y = next_f(), next_f()
            if rel:
                x += cur[0]
                y += cur[1]
            cur = (x, y)
            cur_pts.append(cur)
            last_ctrl = None
        elif c_up == "H":
            x = next_f()
            if rel:
                x += cur[0]
            cur = (x, cur[1])
            cur_pts.append(cur)
            last_ctrl = None
        elif c_up == "V":
            y = next_f()
            if rel:
                y += cur[1]
            cur = (cur[0], y)
            cur_pts.append(cur)
            last_ctrl = None
        elif c_up == "C":
            x1, y1 = next_f(), next_f()
            x2, y2 = next_f(), next_f()
            x, y = next_f(), next_f()
            if rel:
                x1 += cur[0]; y1 += cur[1]
                x2 += cur[0]; y2 += cur[1]
                x += cur[0]; y += cur[1]
            cur_pts.extend(_cubic_bezier(cur, (x1, y1), (x2, y2), (x, y))[1:])
            last_ctrl = (x2, y2)
            cur = (x, y)
        elif c_up == "S":
            if last_cmd and last_cmd.upper() in ("C", "S") and last_ctrl is not None:
                x1 = 2 * cur[0] - last_ctrl[0]
                y1 = 2 * cur[1] - last_ctrl[1]
            else:
                x1, y1 = cur
            x2, y2 = next_f(), next_f()
            x, y = next_f(), next_f()
            if rel:
                x2 += cur[0]; y2 += cur[1]
                x += cur[0]; y += cur[1]
            cur_pts.extend(_cubic_bezier(cur, (x1, y1), (x2, y2), (x, y))[1:])
            last_ctrl = (x2, y2)
            cur = (x, y)
        elif c_up == "Q":
            x1, y1 = next_f(), next_f()
            x, y = next_f(), next_f()
            if rel:
                x1 += cur[0]; y1 += cur[1]
                x += cur[0]; y += cur[1]
            cur_pts.extend(_quad_bezier(cur, (x1, y1), (x, y))[1:])
            last_ctrl = (x1, y1)
            cur = (x, y)
        elif c_up == "T":
            if last_cmd and last_cmd.upper() in ("Q", "T") and last_ctrl is not None:
                x1 = 2 * cur[0] - last_ctrl[0]
                y1 = 2 * cur[1] - last_ctrl[1]
            else:
                x1, y1 = cur
            x, y = next_f(), next_f()
            if rel:
                x += cur[0]; y += cur[1]
            cur_pts.extend(_quad_bezier(cur, (x1, y1), (x, y))[1:])
            last_ctrl = (x1, y1)
            cur = (x, y)
        elif c_up == "A":
            rx, ry = next_f(), next_f()
            rot = next_f()
            laf = int(next_f())
            sf = int(next_f())
            x, y = next_f(), next_f()
            if rel:
                x += cur[0]; y += cur[1]
            cur_pts.extend(_svg_arc(cur, rx, ry, rot, laf, sf, (x, y))[1:])
            cur = (x, y)
            last_ctrl = None
        last_cmd = cmd

    if cur_pts:
        subpaths.append((cur_pts, False))
    return subpaths


def _parse_points(pts_str):
    nums = [float(x) for x in re.findall(r"[-+]?(?:\d*\.\d+|\d+\.?)(?:[eE][-+]?\d+)?", pts_str)]
    return [(nums[i], nums[i + 1]) for i in range(0, len(nums) - 1, 2)]


def _rounded_rect_pts(x, y, w, h, rx, ry):
    rx = min(rx, w / 2.0)
    ry = min(ry, h / 2.0)
    if rx <= 0 or ry <= 0:
        return [(x, y), (x + w, y), (x + w, y + h), (x, y + h), (x, y)]
    pts = []
    # Top-left to top-right
    pts.append((x + rx, y))
    pts.append((x + w - rx, y))
    pts.extend(_svg_arc((x + w - rx, y), rx, ry, 0, 0, 1, (x + w, y + ry), 8)[1:])
    pts.append((x + w, y + h - ry))
    pts.extend(_svg_arc((x + w, y + h - ry), rx, ry, 0, 0, 1, (x + w - rx, y + h), 8)[1:])
    pts.append((x + rx, y + h))
    pts.extend(_svg_arc((x + rx, y + h), rx, ry, 0, 0, 1, (x, y + h - ry), 8)[1:])
    pts.append((x, y + ry))
    pts.extend(_svg_arc((x, y + ry), rx, ry, 0, 0, 1, (x + rx, y), 8)[1:])
    return pts


def _draw_thick_polyline(draw, pts, width_px, closed=False):
    if not pts:
        return
    r = width_px / 2.0
    if len(pts) == 1:
        x, y = pts[0]
        draw.ellipse((x - r, y - r, x + r, y + r), fill=255)
        return
    # Draw each segment + round cap circles at every vertex for true round joins/caps
    # Pillow line(width) doesn't round-cap cleanly, so draw polygon/line + circles
    w_int = max(1, int(round(width_px)))
    for i in range(len(pts) - 1):
        p0, p1 = pts[i], pts[i + 1]
        draw.line([p0, p1], fill=255, width=w_int)
    for x, y in pts:
        draw.ellipse((x - r, y - r, x + r, y + r), fill=255)
    if closed and pts[0] != pts[-1]:
        draw.line([pts[-1], pts[0]], fill=255, width=w_int)


def _apply_transform(pts, transform_str):
    if not transform_str:
        return pts
    # Handle translate(tx, ty) and rotate(deg, cx, cy)
    out = list(pts)
    for m in re.finditer(r"(\w+)\(([^)]+)\)", transform_str):
        fn = m.group(1)
        args = [float(x) for x in re.findall(r"[-+]?(?:\d*\.\d+|\d+\.?)(?:[eE][-+]?\d+)?", m.group(2))]
        if fn == "translate":
            tx = args[0] if len(args) > 0 else 0.0
            ty = args[1] if len(args) > 1 else 0.0
            out = [(x + tx, y + ty) for x, y in out]
        elif fn == "rotate":
            ang = math.radians(args[0])
            cx = args[1] if len(args) > 1 else 0.0
            cy = args[2] if len(args) > 2 else 0.0
            ca, sa = math.cos(ang), math.sin(ang)
            out = [(cx + (x - cx) * ca - (y - cy) * sa, cy + (x - cx) * sa + (y - cy) * ca) for x, y in out]
        elif fn == "scale":
            sx = args[0]
            sy = args[1] if len(args) > 1 else sx
            out = [(x * sx, y * sy) for x, y in out]
    return out


def render_lucide_svg(svg_path, px, stroke_width=2.0, fill_mode=None, inset_scale=1.0):
    """Render a Lucide SVG to a 1-bit list of packed BW1 bytes (MSB-first, 1 = ink).

    fill_mode:
      None          - standard Lucide outline
      'solid_all'   - fill all closed paths/shapes + stroke
      'sun_active'  - fill only <circle> (sun core) + stroke rays
    """
    tree = ET.parse(svg_path)
    root = tree.getroot()
    ss = px * SUPERSAMPLE
    scale = (ss * inset_scale) / 24.0
    offset = (ss * (1.0 - inset_scale)) / 2.0
    img = Image.new("L", (ss, ss), 0)
    draw = ImageDraw.Draw(img)
    sw_px = stroke_width * scale

    def xform(pts):
        return [(x * scale + offset, y * scale + offset) for x, y in pts]

    for elem in root.iter():
        tag = elem.tag.split("}")[-1]
        if tag in ("svg", "g", "defs", "title", "desc"):
            continue
        tf = elem.attrib.get("transform", "")
        elem_fill = elem.attrib.get("fill", "none")
        should_fill = (fill_mode == "solid_all") or (elem_fill not in ("none", "", "transparent"))
        if fill_mode == "sun_active" and tag == "circle":
            should_fill = True

        if tag == "path":
            d = elem.attrib.get("d", "")
            for pts, closed in parse_path_subpaths(d):
                pts = xform(_apply_transform(pts, tf))
                if should_fill and (closed or len(pts) >= 3):
                    draw.polygon(pts, fill=255)
                _draw_thick_polyline(draw, pts, sw_px, closed=closed)
        elif tag == "circle":
            cx = float(elem.attrib.get("cx", 0))
            cy = float(elem.attrib.get("cy", 0))
            r = float(elem.attrib.get("r", 0))
            # Approximate circle as polyline so transform works uniformly
            c_pts = [(cx + r * math.cos(2 * math.pi * i / 48), cy + r * math.sin(2 * math.pi * i / 48)) for i in range(49)]
            c_pts = xform(_apply_transform(c_pts, tf))
            if should_fill:
                draw.polygon(c_pts, fill=255)
            _draw_thick_polyline(draw, c_pts, sw_px, closed=True)
        elif tag == "ellipse":
            cx = float(elem.attrib.get("cx", 0))
            cy = float(elem.attrib.get("cy", 0))
            rx = float(elem.attrib.get("rx", 0))
            ry = float(elem.attrib.get("ry", 0))
            e_pts = [(cx + rx * math.cos(2 * math.pi * i / 48), cy + ry * math.sin(2 * math.pi * i / 48)) for i in range(49)]
            e_pts = xform(_apply_transform(e_pts, tf))
            if should_fill:
                draw.polygon(e_pts, fill=255)
            _draw_thick_polyline(draw, e_pts, sw_px, closed=True)
        elif tag == "rect":
            x = float(elem.attrib.get("x", 0))
            y = float(elem.attrib.get("y", 0))
            w = float(elem.attrib.get("width", 0))
            h = float(elem.attrib.get("height", 0))
            rx = float(elem.attrib.get("rx", elem.attrib.get("ry", 0)))
            ry = float(elem.attrib.get("ry", rx))
            r_pts = xform(_apply_transform(_rounded_rect_pts(x, y, w, h, rx, ry), tf))
            if should_fill:
                draw.polygon(r_pts, fill=255)
            _draw_thick_polyline(draw, r_pts, sw_px, closed=True)
        elif tag == "line":
            x1 = float(elem.attrib.get("x1", 0))
            y1 = float(elem.attrib.get("y1", 0))
            x2 = float(elem.attrib.get("x2", 0))
            y2 = float(elem.attrib.get("y2", 0))
            l_pts = xform(_apply_transform([(x1, y1), (x2, y2)], tf))
            _draw_thick_polyline(draw, l_pts, sw_px, closed=False)
        elif tag in ("polyline", "polygon"):
            p_pts = xform(_apply_transform(_parse_points(elem.attrib.get("points", "")), tf))
            closed = (tag == "polygon")
            if should_fill and len(p_pts) >= 3:
                draw.polygon(p_pts, fill=255)
            _draw_thick_polyline(draw, p_pts, sw_px, closed=closed)

    down = img.resize((px, px), Image.Resampling.LANCZOS)
    pix = down.load()
    stride = (px + 7) // 8
    packed = []
    for y in range(px):
        for xb in range(0, px, 8):
            byte = 0
            for b in range(8):
                x = xb + b
                if x < px and pix[x, y] >= THRESHOLD:
                    byte |= 0x80 >> b
            packed.append(byte)
    assert len(packed) == stride * px
    return packed, down


# ---------------------------------------------------------------------------
# Icon manifest: (cpp_name, lucide_svg, size_px, fill_mode, inset_scale)
# ---------------------------------------------------------------------------
ICONS_32 = [
    ("goTo", "compass", 32, None, 1.0),
    ("listen", "headphones", 32, None, 1.0),
    ("type", "type", 32, None, 1.0),
    ("page", "layout-template", 32, None, 1.0),
    ("more", "layout-grid", 32, None, 1.0),
    ("book", "book-open", 32, None, 1.0),
    ("display", "monitor", 32, None, 1.0),
    ("control", "sliders-horizontal", 32, None, 1.0),
    ("system", "settings", 32, None, 1.0),
    ("close", "x", 32, None, 1.0),
    ("play", "play", 32, "solid_all", 0.90),
    ("stop", "square", 32, "solid_all", 0.85),
    ("library", "library-big", 32, None, 1.0),
    ("stats", "chart-column", 32, None, 1.0),
    ("transfer", "arrow-left-right", 32, None, 1.0),
    ("bookmark", "bookmark", 32, None, 1.0),
    ("weather", "cloud-sun", 32, None, 1.0),
    ("sun", "sun", 32, None, 1.0),
    ("sunActive", "sun", 32, "sun_active", 1.0),
    ("moon", "moon", 32, None, 1.0),
    ("moonActive", "moon", 32, "solid_all", 1.0),
    ("wifi", "wifi", 32, None, 1.0),
    ("hotspot", "radio", 32, None, 1.0),
    ("usb", "usb", 32, None, 1.0),
    ("folder", "folder", 32, None, 1.0),
    ("file", "file", 32, None, 1.0),
    ("textFile", "file-text", 32, None, 1.0),
    ("imageFile", "image", 32, None, 1.0),
    ("recent", "clock", 32, None, 1.0),
    ("newBooks", "sparkles", 32, None, 1.0),
    ("authors", "users", 32, None, 1.0),
    ("back", "arrow-left", 32, None, 1.0),
    ("chevron", "chevron-right", 24, None, 1.0),
    ("cloud", "cloud", 32, None, 1.0),
    ("partlyNight", "cloud-moon", 32, None, 1.0),
    ("fog", "cloud-fog", 32, None, 1.0),
    ("drizzle", "cloud-drizzle", 32, None, 1.0),
    ("rain", "cloud-rain", 32, None, 1.0),
    ("snow", "snowflake", 32, None, 1.0),
    ("thunder", "cloud-lightning", 32, None, 1.0),
    ("unknown", "circle-question-mark", 32, None, 1.0),
    ("volumeOn", "volume-2", 32, None, 1.0),
    ("volumeMute", "volume-x", 32, None, 1.0),
]

ICONS_24 = [
    ("backSm", "arrow-left", 24, None, 1.0),
    ("closeSm", "x", 24, None, 1.0),
    ("listView", "list", 24, None, 1.0),
    ("gridView", "layout-grid", 24, None, 1.0),
    ("playSm", "play", 24, "solid_all", 0.85),
    ("stopSm", "square", 24, "solid_all", 0.80),
    ("checkSm", "check", 24, None, 1.0),
    ("refreshSm", "refresh-cw", 24, None, 1.0),
    ("settingsSm", "settings", 24, None, 1.0),
]

ICONS_44 = [
    ("navLibrary", "library-big", 44, None, 1.0),
    ("navStats", "chart-column", 44, None, 1.0),
    ("navMore", "ellipsis", 44, None, 1.0),
    ("navTransfer", "arrow-left-right", 44, None, 1.0),
    ("navSettings", "settings", 44, None, 1.0),
    ("navBookmark", "bookmark", 44, None, 1.0),
    ("navWeather", "cloud-sun", 44, None, 1.0),
    ("navRecent", "clock", 44, None, 1.0),
]

ICONS_64 = [
    ("weatherHeroSun", "sun", 64, None, 1.0),
    ("weatherHeroMoon", "moon", 64, None, 1.0),
    ("weatherHeroPartlyDay", "cloud-sun", 64, None, 1.0),
    ("weatherHeroPartlyNight", "cloud-moon", 64, None, 1.0),
    ("weatherHeroCloud", "cloud", 64, None, 1.0),
    ("weatherHeroFog", "cloud-fog", 64, None, 1.0),
    ("weatherHeroDrizzle", "cloud-drizzle", 64, None, 1.0),
    ("weatherHeroRain", "cloud-rain", 64, None, 1.0),
    ("weatherHeroSnow", "snowflake", 64, None, 1.0),
    ("weatherHeroThunder", "cloud-lightning", 64, None, 1.0),
    ("weatherHeroUnknown", "circle-question-mark", 64, None, 1.0),
]


def format_bytes(data, per_row=16):
    lines = []
    for i in range(0, len(data), per_row):
        chunk = ", ".join(f"0x{b:02X}" for b in data[i : i + per_row])
        lines.append(f"    {chunk},")
    return "\n".join(lines)


def build_contact_sheet(rendered_items, out_path):
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    cols = 6
    cell_w = 210
    cell_h = 112
    rows = (len(rendered_items) + cols - 1) // cols
    sheet = Image.new("RGB", (cols * cell_w + 20, rows * cell_h + 20), (245, 245, 245))
    draw = ImageDraw.Draw(sheet)
    font = ImageFont.load_default()

    for idx, (name, px, packed) in enumerate(rendered_items):
        r = idx // cols
        c = idx % cols
        x0 = 10 + c * cell_w
        y0 = 10 + r * cell_h
        draw.rectangle([x0, y0, x0 + cell_w - 8, y0 + cell_h - 8], fill=(255, 255, 255), outline=(180, 180, 180))

        # Reconstruct 1-bit image from packed bytes
        stride = (px + 7) // 8
        bw = Image.new("L", (px, px), 255)
        bwpix = bw.load()
        for y in range(px):
            for x in range(px):
                if (packed[y * stride + (x // 8)] >> (7 - (x % 8))) & 1:
                    bwpix[x, y] = 0

        # Draw 1x black-on-white
        disp1 = bw.convert("RGB")
        sheet.paste(disp1, (x0 + 10, y0 + 26))

        # Draw 1x white-on-black pill
        inv = Image.new("RGB", (px + 12, px + 12), (18, 18, 18))
        invpix = inv.load()
        for y in range(px):
            for x in range(px):
                if bwpix[x, y] == 0:
                    invpix[x + 6, y + 6] = (255, 255, 255)
        if px <= 44:
            sheet.paste(inv, (x0 + 18 + px, y0 + 20))

        draw.text((x0 + 8, y0 + 6), f"{name} ({px}px)", fill=(20, 20, 20), font=font)

    sheet.save(out_path)
    print(f"Wrote contact sheet: {out_path}")


def main():
    all_specs = ICONS_32 + ICONS_24 + ICONS_44 + ICONS_64
    lines = [
        "#pragma once",
        "",
        "#include <FreeInkUICore.h>",
        "",
        "// Generated by scripts/gen_metalio_icons.py from Lucide SVGs (stroke=2.0px, round caps/joins).",
        "// Format: 1-bit MSB-first BW1 (set bit = ink) at native pixel sizes (24, 32, 44, 64px).",
        "namespace MetalioNavIcons {",
        "",
        "inline constexpr int16_t iconSize = 32;",
        "inline constexpr int16_t iconSizeSm = 24;",
        "inline constexpr int16_t iconSizeLg = 44;",
        "inline constexpr int16_t iconSizeHero = 64;",
        "",
    ]

    rendered = []
    for name, svg_name, px, fill_mode, inset in all_specs:
        svg_path = os.path.join(SVG_DIR, f"{svg_name}.svg")
        if not os.path.exists(svg_path):
            print(f"ERROR: Missing SVG {svg_path}", file=sys.stderr)
            sys.exit(1)
        # Hero 64px icons look slightly crisper at stroke 1.85 in 24px viewBox
        sw = 1.85 if px >= 64 else 2.0
        packed, _ = render_lucide_svg(svg_path, px, stroke_width=sw, fill_mode=fill_mode, inset_scale=inset)
        rendered.append((name, px, packed))
        lines.append(f"// {name}: lucide/{svg_name} ({px}x{px})")
        lines.append(f"inline constexpr uint8_t {name}Bits[] = {{")
        lines.append(format_bytes(packed))
        lines.append("};")
        lines.append(
            f"inline constexpr freeink::ui::BitmapRef {name}{{{name}Bits, {px}, {px}, freeink::ui::BitmapFormat::BW1}};"
        )
        lines.append("")

    lines.append("}  // namespace MetalioNavIcons")
    lines.append("")

    with open(OUT_HEADER, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines))
    print(f"Wrote {OUT_HEADER}: {len(all_specs)} icons")
    build_contact_sheet(rendered, DEFAULT_SHEET)


if __name__ == "__main__":
    main()
