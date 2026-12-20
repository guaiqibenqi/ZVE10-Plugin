#!/usr/bin/env python3
"""
高精度镜头畸变、锐度与微反差检测图生成器 (ISO 12233 风格 + 畸变正方形网格 + 西门子星标 + 斜边靶 + 灰阶颗粒条)。
支持输出 3:2 全画幅拍照版 (4500x3000) 与 16:9 4K 显示器无损满屏版 (3840x2160)。
"""
from __future__ import annotations

import argparse
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

FONT_REG_CANDIDATES = [
    r"C:\Windows\Fonts\msyh.ttc",
    r"C:\Windows\Fonts\arial.ttf",
    r"C:\Windows\Fonts\segoeui.ttf",
]
FONT_BOLD_CANDIDATES = [
    r"C:\Windows\Fonts\msyhbd.ttc",
    r"C:\Windows\Fonts\arialbd.ttf",
    r"C:\Windows\Fonts\segoeuib.ttf",
]


def load_font(size: int, bold: bool = False) -> ImageFont.FreeTypeFont | ImageFont.ImageFont:
    cands = FONT_BOLD_CANDIDATES if bold else FONT_REG_CANDIDATES
    for p in cands:
        if Path(p).exists():
            try:
                return ImageFont.truetype(p, size)
            except OSError:
                pass
    return ImageFont.load_default()


def draw_siemens_star(
    canvas: np.ndarray,
    cx: float,
    cy: float,
    radius: float,
    spokes: int = 36,
    inner_ratio: float = 0.045,
    ring_ratio: float = 0.035,
    aa_ss: int = 4,
) -> None:
    """用解析超采样绘制无锯齿纯黑白西门子星标。"""
    r_outer = radius
    r_inner = radius * inner_ratio
    r_ring = radius * (1.0 + ring_ratio)

    x0 = max(0, int(np.floor(cx - r_ring - 2)))
    x1 = min(canvas.shape[1], int(np.ceil(cx + r_ring + 2)))
    y0 = max(0, int(np.floor(cy - r_ring - 2)))
    y1 = min(canvas.shape[0], int(np.ceil(cy + r_ring + 2)))

    sub = (np.arange(aa_ss) + 0.5) / aa_ss - 0.5
    xs = np.arange(x0, x1, dtype=np.float64) - cx
    ys = np.arange(y0, y1, dtype=np.float64) - cy

    acc = np.zeros((y1 - y0, x1 - x0), dtype=np.float64)
    sector_angle = np.pi / spokes  # 半周期角度（黑/白各占 pi/spokes）

    for dy in sub:
        yy = (ys + dy)[:, None]
        for dx in sub:
            xx = (xs + dx)[None, :]
            rr = np.hypot(xx, yy)
            ang = np.arctan2(yy, xx)
            # 外圈细黑环
            in_ring = (rr >= r_outer) & (rr <= r_ring)
            # 内核白点避免像素混叠糊死
            in_core = rr < r_inner
            in_star = (rr >= r_inner) & (rr < r_outer)
            is_black_spoke = (np.floor(ang / sector_angle).astype(np.int32) & 1) == 0

            val = np.ones_like(rr) * 255.0
            val[in_star & is_black_spoke] = 12.0
            val[in_ring] = 12.0
            val[in_core] = 255.0
            acc += val

    patch = np.clip(np.rint(acc / (aa_ss * aa_ss)), 0, 255).astype(np.uint8)
    mask_x, mask_y = np.meshgrid(xs, ys)
    rr_c = np.hypot(mask_x, mask_y)
    keep = rr_c <= (r_ring + 1.5)
    for c in range(3):
        region = canvas[y0:y1, x0:x1, c]
        region[keep] = patch[keep]


def draw_slanted_edge(
    canvas: np.ndarray,
    cx: float,
    cy: float,
    size: float,
    angle_deg: float = 5.0,
    dark_val: int = 16,
    light_val: int = 248,
    aa_ss: int = 4,
) -> None:
    """绘制标准 5° 倾斜边缘锐度/MTF50/白边过冲靶块。"""
    half = size * 0.5
    x0 = max(0, int(np.floor(cx - half - 2)))
    x1 = min(canvas.shape[1], int(np.ceil(cx + half + 2)))
    y0 = max(0, int(np.floor(cy - half - 2)))
    y1 = min(canvas.shape[0], int(np.ceil(cy + half + 2)))

    rad = np.deg2rad(angle_deg)
    nx = np.cos(rad)
    ny = np.sin(rad)

    sub = (np.arange(aa_ss) + 0.5) / aa_ss - 0.5
    xs = np.arange(x0, x1, dtype=np.float64) - cx
    ys = np.arange(y0, y1, dtype=np.float64) - cy

    acc = np.zeros((y1 - y0, x1 - x0), dtype=np.float64)
    border = max(2.0, size * 0.025)
    for dy in sub:
        yy = (ys + dy)[:, None]
        for dx in sub:
            xx = (xs + dx)[None, :]
            in_box = (np.abs(xx) <= half) & (np.abs(yy) <= half)
            on_border = in_box & ((np.abs(xx) >= half - border) | (np.abs(yy) >= half - border))
            side = (xx * nx + yy * ny) < 0.0
            val = np.where(side, float(dark_val), float(light_val))
            val = np.where(on_border, 20.0, val)
            val = np.where(~in_box, 255.0, val)
            acc += val

    patch = np.clip(np.rint(acc / (aa_ss * aa_ss)), 0, 255).astype(np.uint8)
    for c in range(3):
        canvas[y0:y1, x0:x1, c] = patch


def draw_resolution_wedge(
    canvas: np.ndarray,
    cx: float,
    cy: float,
    length: float,
    width_wide: float,
    width_narrow: float,
    orientation: str,  # 'N', 'S', 'W', 'E' (方向指向外缘，越靠中心/尖端越密)
    num_bars: int = 9,
    aa_ss: int = 4,
) -> None:
    """绘制 ISO 12233 风格高对比楔形收敛分辨率线对（9 黑 + 8 白间隙）。"""
    half_l = length * 0.5
    half_w = width_wide * 0.52
    if orientation in ("N", "S"):
        bx0, bx1 = int(np.floor(cx - half_w - 2)), int(np.ceil(cx + half_w + 2))
        by0, by1 = int(np.floor(cy - half_l - 2)), int(np.ceil(cy + half_l + 2))
    else:
        bx0, bx1 = int(np.floor(cx - half_l - 2)), int(np.ceil(cx + half_l + 2))
        by0, by1 = int(np.floor(cy - half_w - 2)), int(np.ceil(cy + half_w + 2))

    bx0, by0 = max(0, bx0), max(0, by0)
    bx1, by1 = min(canvas.shape[1], bx1), min(canvas.shape[0], by1)

    xs = np.arange(bx0, bx1, dtype=np.float64) - cx
    ys = np.arange(by0, by1, dtype=np.float64) - cy
    sub = (np.arange(aa_ss) + 0.5) / aa_ss - 0.5

    total_slots = 2 * num_bars - 1  # 奇数槽位为黑条，偶数槽位为白空隙
    acc = np.zeros((by1 - by0, bx1 - bx0), dtype=np.float64)

    for dy in sub:
        yy = (ys + dy)[:, None]
        for dx in sub:
            xx = (xs + dx)[None, :]
            if orientation == "N":
                # 顶部宽、底部（靠近中心）窄
                u = (yy + half_l) / length  # 0 at top, 1 at bottom
                v = xx
            elif orientation == "S":
                u = (half_l - yy) / length  # 0 at bottom, 1 at top (center)
                v = xx
            elif orientation == "W":
                u = (xx + half_l) / length  # 0 at left, 1 at right (center)
                v = yy
            else:  # 'E'
                u = (half_l - xx) / length  # 0 at right, 1 at left (center)
                v = yy

            in_u = (u >= 0.0) & (u <= 1.0)
            u_c = np.clip(u, 0.0, 1.0)
            # 双曲线非线形收敛，让高线频区域占比更舒展
            w_cur = width_wide + (width_narrow - width_wide) * (u_c ** 0.72)
            half_cur = w_cur * 0.5
            in_v = np.abs(v) <= half_cur
            norm_v = (v + half_cur) / np.maximum(w_cur, 1e-6)
            slot = np.floor(norm_v * total_slots).astype(np.int32)
            is_bar = in_u & in_v & ((slot & 1) == 0) & (slot >= 0) & (slot < total_slots)
            val = np.where(is_bar, 12.0, 255.0)
            acc += val

    patch = np.clip(np.rint(acc / (aa_ss * aa_ss)), 0, 255).astype(np.uint8)
    for c in range(3):
        canvas[by0:by1, bx0:bx1, c] = patch


def draw_pixel_bars(draw: ImageDraw.ImageDraw, x: int, y: int, block_px: int, font: ImageFont.ImageFont) -> None:
    """绘制整数像素对齐的 1px/2px/3px/4px 横竖线对块（零抗锯齿，直测传感器与锐化）。"""
    # 外框白底黑边
    pad = 12
    gap = 10
    lbl_h = 24
    cell_w = block_px
    cell_h = block_px + lbl_h
    w = pad * 2 + cell_w * 2 + gap
    h = pad * 2 + cell_h * 2 + gap
    draw.rectangle([x, y, x + w, y + h], fill=(255, 255, 255), outline=(20, 20, 20), width=2)

    specs = [(1, 0, 0), (2, 1, 0), (3, 0, 1), (4, 1, 1)]
    bar_h = block_px - 4
    for pitch, gx, gy in specs:
        ox = x + pad + gx * (cell_w + gap)
        oy = y + pad + gy * (cell_h + gap)
        # 左半画垂直条纹，右半画水平条纹
        half_w = (cell_w - 6) // 2
        for px in range(0, half_w, pitch * 2):
            x_end = min(ox + px + pitch - 1, ox + half_w - 1)
            if ox + px <= x_end:
                draw.rectangle([ox + px, oy, x_end, oy + bar_h], fill=(10, 10, 10))
        ox2 = ox + half_w + 6
        for py in range(0, bar_h, pitch * 2):
            y_end = min(oy + py + pitch - 1, oy + bar_h - 1)
            if oy + py <= y_end:
                draw.rectangle([ox2, oy + py, ox2 + half_w - 1, y_end], fill=(10, 10, 10))
        draw.text((ox + cell_w // 2, oy + bar_h + lbl_h // 2 + 2), f"{pitch}px", fill=(20, 20, 20), font=font, anchor="mm")


def draw_crosshair(draw: ImageDraw.ImageDraw, cx: int, cy: int, arm: int, color=(20, 20, 20), accent=(205, 35, 35)) -> None:
    draw.line([(cx - arm, cy), (cx + arm, cy)], fill=color, width=2)
    draw.line([(cx, cy - arm), (cx, cy + arm)], fill=color, width=2)
    r = max(4, arm // 4)
    draw.ellipse([cx - r, cy - r, cx + r, cy + r], outline=accent, width=2)


def generate_chart(width: int, height: int, out_path: Path) -> None:
    # 浅灰中性纸白底，便于把白色靶区衬托出来，同时保护显示器拍图不过曝
    canvas = np.full((height, width, 3), 255, dtype=np.uint8)
    img = Image.fromarray(canvas, mode="RGB")
    draw = ImageDraw.Draw(img)

    H = float(height)
    W = float(width)
    cx = width // 2
    cy = height // 2
    margin = max(24, int(round(0.024 * H)))

    # 1) 严格正方形畸变网格（保证横纵网格间距 100% 相等，以便肉眼直观发现畸变）
    step = max(32, int(round(H / 16.0)))
    grid_col = (195, 198, 202)
    grid_major = (128, 134, 142)

    # 垂直线（从中心向两侧严格对称）
    k = 0
    while cx + k * step < width - margin:
        col = grid_major if (k % 2 == 0) else grid_col
        w_line = 2 if (k % 2 == 0) else 1
        draw.line([(cx + k * step, margin), (cx + k * step, height - margin)], fill=col, width=w_line)
        if k > 0:
            draw.line([(cx - k * step, margin), (cx - k * step, height - margin)], fill=col, width=w_line)
        k += 1

    # 水平线（从中心向上下严格对称）
    k = 0
    while cy + k * step < height - margin:
        col = grid_major if (k % 2 == 0) else grid_col
        w_line = 2 if (k % 2 == 0) else 1
        draw.line([(margin, cy + k * step), (width - margin, cy + k * step)], fill=col, width=w_line)
        if k > 0:
            draw.line([(margin, cy - k * step), (width - margin, cy - k * step)], fill=col, width=w_line)
        k += 1

    # 2) 外围畸变检测主框（双层高对比框 + 红色 70%/90% 像场参考圆 + 对角线）
    draw.rectangle([margin, margin, width - margin, height - margin], outline=(15, 15, 15), width=4)
    in_m = margin + int(round(0.010 * H))
    draw.rectangle([in_m, in_m, width - in_m, height - in_m], outline=(60, 60, 60), width=2)

    # 浅色对角线 & 三分/像场辅助圆
    draw.line([(margin, margin), (width - margin, height - margin)], fill=(212, 216, 222), width=1)
    draw.line([(width - margin, margin), (margin, height - margin)], fill=(212, 216, 222), width=1)
    for rf, col in [(0.22 * H, (175, 180, 188)), (0.370 * H, (145, 152, 162)), (0.452 * H, (200, 60, 60))]:
        r_i = int(round(rf))
        draw.ellipse([cx - r_i, cy - r_i, cx + r_i, cy + r_i], outline=col, width=2)

    # 四角 L 形对准刻度尺
    arm_l = int(round(0.055 * H))
    for sx, sy, dx, dy in [
        (margin, margin, 1, 1),
        (width - margin, margin, -1, 1),
        (margin, height - margin, 1, -1),
        (width - margin, height - margin, -1, -1),
    ]:
        draw.line([(sx, sy), (sx + dx * arm_l, sy)], fill=(205, 30, 30), width=5)
        draw.line([(sx, sy), (sx, sy + dy * arm_l)], fill=(205, 30, 30), width=5)

    # 转回 numpy 画高精度抗锯齿矢量靶块（星标、斜边、楔形分辨率线对）
    canvas = np.array(img)

    # 3) 中央主靶区：大西门子星标 + 4 个楔形分辨率线束 + 4 个斜边靶
    draw_siemens_star(canvas, cx, cy, radius=0.130 * H, spokes=36, inner_ratio=0.055, ring_ratio=0.025, aa_ss=4)

    wedge_len = 0.165 * H
    wedge_w0 = 0.088 * H
    wedge_w1 = 0.015 * H
    wedge_off = 0.242 * H
    draw_resolution_wedge(canvas, cx, cy - wedge_off, wedge_len, wedge_w0, wedge_w1, "N", num_bars=9, aa_ss=4)
    draw_resolution_wedge(canvas, cx, cy + wedge_off, wedge_len, wedge_w0, wedge_w1, "S", num_bars=9, aa_ss=4)
    draw_resolution_wedge(canvas, cx - wedge_off, cy, wedge_len, wedge_w0, wedge_w1, "W", num_bars=9, aa_ss=4)
    draw_resolution_wedge(canvas, cx + wedge_off, cy, wedge_len, wedge_w0, wedge_w1, "E", num_bars=9, aa_ss=4)

    # 四个象限 5° 斜边靶（两组高对比测极限锐度/Halo，两组中低对比测黑柔与微反差）
    sl_off = 0.178 * H
    sl_sz = 0.092 * H
    draw_slanted_edge(canvas, cx - sl_off, cy - sl_off, sl_sz, angle_deg=5.0, dark_val=14, light_val=248)
    draw_slanted_edge(canvas, cx + sl_off, cy + sl_off, sl_sz, angle_deg=-5.0, dark_val=14, light_val=248)
    draw_slanted_edge(canvas, cx + sl_off, cy - sl_off, sl_sz, angle_deg=5.0, dark_val=76, light_val=182)
    draw_slanted_edge(canvas, cx - sl_off, cy + sl_off, sl_sz, angle_deg=-5.0, dark_val=76, light_val=182)

    # 4) 四角星标（90% 边角像场）与左右中边星标/斜边
    corner_star_r = 0.082 * H
    corner_dx = margin + int(round(0.118 * H))
    corner_dy = margin + int(round(0.118 * H))
    corners = [
        (corner_dx, corner_dy),
        (width - corner_dx, corner_dy),
        (corner_dx, height - corner_dy),
        (width - corner_dx, height - corner_dy),
    ]
    for kx, ky in corners:
        draw_siemens_star(canvas, kx, ky, radius=corner_star_r, spokes=24, inner_ratio=0.07, ring_ratio=0.03, aa_ss=4)

    # 左右中边（x = cx +- 0.56 * H）：垂直楔形 + 5° 斜边
    side_x = int(round(0.555 * H))
    if side_x + int(round(0.08 * H)) < width - margin:
        for sgn in (-1, 1):
            sx = cx + sgn * side_x
            draw_siemens_star(canvas, sx, cy - int(round(0.095 * H)), radius=0.072 * H, spokes=24, inner_ratio=0.07, ring_ratio=0.03, aa_ss=4)
            draw_slanted_edge(canvas, sx, cy + int(round(0.085 * H)), size=0.090 * H, angle_deg=5.0 * sgn, dark_val=14, light_val=248)

    # 转回 PIL 绘制文字、1px..4px 硬边缘线对、灰阶条、色块与中心对准十字
    img = Image.fromarray(canvas, mode="RGB")
    draw = ImageDraw.Draw(img)

    f_title = load_font(max(18, int(round(0.017 * H))), bold=True)
    f_sub = load_font(max(13, int(round(0.012 * H))), bold=False)
    f_tag = load_font(max(11, int(round(0.010 * H))), bold=True)

    # 5) 四个角星标内侧放置 1px/2px/3px/4px 精确像素级黑白条栅
    blk_px = max(34, int(round(0.030 * H)))
    blk_w = 24 + blk_px * 2 + 10
    blk_h = 24 + (blk_px + 24) * 2 + 10
    draw_pixel_bars(draw, corner_dx + int(round(0.105 * H)), corner_dy - blk_h // 2, blk_px, f_tag)
    draw_pixel_bars(draw, width - corner_dx - int(round(0.105 * H)) - blk_w, corner_dy - blk_h // 2, blk_px, f_tag)
    draw_pixel_bars(draw, corner_dx + int(round(0.105 * H)), height - corner_dy - blk_h // 2, blk_px, f_tag)
    draw_pixel_bars(draw, width - corner_dx - int(round(0.105 * H)) - blk_w, height - corner_dy - blk_h // 2, blk_px, f_tag)

    # 6) 顶部标题标牌（白底黑字不遮挡网格）
    aspect_lbl = f"{width}x{height} ({'16:9 4K' if width * 9 == height * 16 else '3:2 Full Frame'})"
    title_txt = f"LENS DISTORTION & SHARPNESS TEST CHART  |  {aspect_lbl}"
    tw = draw.textlength(title_txt, font=f_title)
    tx0 = int(cx - tw / 2 - 18)
    tx1 = int(cx + tw / 2 + 18)
    ty0 = margin + int(round(0.016 * H))
    ty1 = ty0 + int(round(0.032 * H))
    draw.rectangle([tx0, ty0, tx1, ty1], fill=(255, 255, 255), outline=(25, 25, 25), width=2)
    draw.text((cx, (ty0 + ty1) // 2), title_txt, fill=(15, 15, 15), font=f_title, anchor="mm")

    # 中心对准十字 + 中心靶区刻度标签
    draw_crosshair(draw, cx, cy, arm=int(round(0.018 * H)), color=(220, 30, 30), accent=(220, 30, 30))
    pad_lbl = max(18, int(round(0.010 * H)))
    for lbl, lx, ly in [
        ("CENTER STAR 36", cx, int(cy + 0.148 * H)),
        ("V-RES 200..2000", cx, int(cy - wedge_off - wedge_len * 0.5 - pad_lbl)),
        ("H-RES 200..2000", int(cx - wedge_off), int(cy - wedge_w0 * 0.52 - pad_lbl)),
        ("H-RES 200..2000", int(cx + wedge_off), int(cy - wedge_w0 * 0.52 - pad_lbl)),
        ("EDGE 5° MTF", int(cx - sl_off), int(cy - sl_off - sl_sz * 0.5 - pad_lbl)),
        ("LOW-CON 5°", int(cx + sl_off), int(cy - sl_off - sl_sz * 0.5 - pad_lbl)),
    ]:
        draw.text((lx, ly), lbl, fill=(35, 35, 35), font=f_sub, anchor="mm")

    # 7) 底部 16 级灰阶条 + 6 色测试色块（便于同时测暗部颗粒、过渡与色散）
    bar_w = int(round(0.56 * H))
    bar_h = int(round(0.044 * H))
    bx_start = cx - bar_w // 2
    by_start = height - margin - int(round(0.018 * H)) - bar_h
    draw.rectangle([bx_start - 3, by_start - 3, bx_start + bar_w + 3, by_start + bar_h + 3], fill=(255, 255, 255), outline=(20, 20, 20), width=2)

    n_steps = 16
    step_w = bar_w / n_steps
    for i in range(n_steps):
        g = int(round(8 + i * (240.0 / (n_steps - 1))))
        sx0 = int(round(bx_start + i * step_w))
        sx1 = int(round(bx_start + (i + 1) * step_w))
        draw.rectangle([sx0, by_start, sx1, by_start + bar_h], fill=(g, g, g))
    draw.text((cx, by_start - max(16, int(round(0.010 * H)))), "16-STEP GRAYSCALE (SHADOW GRAIN & TONAL ROLLOFF)", fill=(30, 30, 30), font=f_tag, anchor="mm")

    # 左右各 3 个色块 (R, G, B / C, M, Y)
    sw_size = int(round(0.036 * H))
    left_colors = [(210, 38, 38), (36, 172, 68), (38, 92, 220)]
    right_colors = [(32, 182, 205), (205, 45, 165), (228, 195, 32)]
    for idx_c, col in enumerate(left_colors):
        cx_s = bx_start - 24 - (3 - idx_c) * (sw_size + 6)
        draw.rectangle([cx_s, by_start + 4, cx_s + sw_size, by_start + 4 + sw_size], fill=col, outline=(25, 25, 25), width=2)
    for idx_c, col in enumerate(right_colors):
        cx_s = bx_start + bar_w + 24 + idx_c * (sw_size + 6)
        draw.rectangle([cx_s, by_start + 4, cx_s + sw_size, by_start + 4 + sw_size], fill=col, outline=(25, 25, 25), width=2)

    out_path.parent.mkdir(parents=True, exist_ok=True)
    img.save(out_path, format="PNG", optimize=True)
    print(f"Generated {out_path} ({width}x{height})")


def main() -> None:
    parser = argparse.ArgumentParser(description="生成镜头畸变与锐度检测图卡")
    parser.add_argument("--out-dir", default=str(Path(__file__).resolve().parent))
    args = parser.parse_args()
    out_dir = Path(args.out_dir)

    generate_chart(3840, 2160, out_dir / "lens_chart_3840x2160_16x9.png")
    generate_chart(4500, 3000, out_dir / "lens_chart_4500x3000_3x2.png")


if __name__ == "__main__":
    main()
