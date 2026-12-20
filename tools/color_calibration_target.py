#!/usr/bin/env python3
"""
ZV-E10 Phase 2 色彩响应标定靶图生成与透视采样分析工具。

子命令：
  1. generate [--out PATH]
     生成 1920x1080 96 色块标定图（四角高对比双环方标 + 24 ColorChecker + 24 色相环 + 24 灰阶 + 24 3D 样点）。
  2. sample <photo.jpg> [--json PATH] [--debug-img PATH]
     自动定位四角靶标（或降级手动/边界框回退），执行透视拉正并提取 96 色块中心均值 RGB/YCbCr。
"""

from __future__ import annotations

import argparse
import colorsys
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

WIDTH = 1920
HEIGHT = 1080
GRID_COLS = 12
GRID_ROWS = 8

# 四角靶标中心坐标（留足安全边距）
MARKERS = [
    (90, 90),                   # top-left
    (WIDTH - 90, 90),           # top-right
    (WIDTH - 90, HEIGHT - 90),  # bottom-right
    (90, HEIGHT - 90),          # bottom-left
]

# ColorChecker Classic 24 块标准 sRGB 近似值
COLORCHECKER_24 = [
    (115, 82, 68), (194, 150, 130), (98, 122, 157), (87, 108, 67), (133, 128, 177), (103, 189, 170),
    (214, 126, 44), (80, 91, 166), (193, 90, 99), (94, 60, 108), (157, 188, 64), (224, 163, 46),
    (56, 61, 150), (70, 148, 73), (175, 54, 60), (231, 199, 31), (187, 86, 149), (8, 133, 161),
    (243, 243, 242), (200, 200, 200), (160, 160, 160), (122, 122, 121), (85, 85, 85), (52, 52, 52),
]

# 24 个 3D 颜色/亮度交叉测试块（低/中/高亮度 + 肤色与典型色彩）
CUBE_SAMPLES_24 = [
    (45, 25, 25), (25, 45, 25), (25, 25, 50), (50, 45, 25), (25, 45, 50), (48, 28, 48),
    (130, 75, 70), (75, 130, 80), (70, 85, 145), (140, 130, 75), (70, 135, 140), (135, 80, 135),
    (230, 155, 145), (150, 225, 155), (150, 170, 240), (235, 220, 140), (145, 225, 235), (230, 155, 225),
    (225, 185, 160), (198, 148, 122), (165, 118, 95), (125, 170, 205), (95, 145, 120), (180, 165, 125),
]


def build_96_patches() -> list[tuple[int, int, int]]:
    patches: list[tuple[int, int, int]] = []
    # 0..23: ColorChecker 24
    patches.extend(COLORCHECKER_24)
    # 24..47: 24 色相环 (H=0..345°, S=0.85, V=0.90)
    for k in range(24):
        r, g, b = colorsys.hsv_to_rgb(k / 24.0, 0.85, 0.90)
        patches.append((int(round(r * 255)), int(round(g * 255)), int(round(b * 255))))
    # 48..71: 24 级线性灰阶 (0..255)
    for k in range(24):
        v = int(round(k * 255.0 / 23.0))
        patches.append((v, v, v))
    # 72..95: 3D 低/中/高亮度交叉采样点
    patches.extend(CUBE_SAMPLES_24)
    assert len(patches) == 96
    return patches


def grid_rect_for_idx(idx: int) -> tuple[int, int, int, int]:
    """返回第 idx (0..95) 号色块在 1920x1080 画布上的 (x0, y0, x1, y1)。"""
    r = idx // GRID_COLS
    c = idx % GRID_COLS
    area_x0, area_y0 = 175, 110
    area_w = WIDTH - 350
    area_h = HEIGHT - 220
    cw = area_w / GRID_COLS
    ch = area_h / GRID_ROWS
    pad_x = 8
    pad_y = 8
    x0 = int(round(area_x0 + c * cw + pad_x))
    y0 = int(round(area_y0 + r * ch + pad_y))
    x1 = int(round(area_x0 + (c + 1) * cw - pad_x))
    y1 = int(round(area_y0 + (r + 1) * ch - pad_y))
    return x0, y0, x1, y1


def generate_target(out_path: Path) -> None:
    # 中灰底减少杂散眩光
    img = Image.new("RGB", (WIDTH, HEIGHT), (32, 32, 32))
    draw = ImageDraw.Draw(img)

    # 绘制四角高对比定位靶标（白外框 + 黑中框 + 亮绿/红/蓝特征内点区分象限，但外部定位用黑白对称度）
    for mx, my in MARKERS:
        draw.rectangle([mx - 52, my - 52, mx + 52, my + 52], fill=(245, 245, 245))
        draw.rectangle([mx - 36, my - 36, mx + 36, my + 36], fill=(10, 10, 10))
        draw.rectangle([mx - 14, my - 14, mx + 14, my + 14], fill=(245, 245, 245))

    patches = build_96_patches()
    for idx, rgb in enumerate(patches):
        x0, y0, x1, y1 = grid_rect_for_idx(idx)
        draw.rectangle([x0, y0, x1, y1], fill=rgb)

    out_path.parent.mkdir(parents=True, exist_ok=True)
    img.save(out_path, format="PNG")
    print(f"OK generated calibration target: {out_path} ({WIDTH}x{HEIGHT}, 96 patches)")


def find_marker_in_quadrant(gray: np.ndarray, qx0: int, qy0: int, qx1: int, qy1: int) -> tuple[float, float]:
    """
    在指定象限内定位黑环白芯同心靶标：寻找白框内包黑框内包白芯的质心。
    先用双尺度核相关性锁定峰值，再做亚像素加权质心精修。
    """
    sub = gray[qy0:qy1, qx0:qx1]
    h, w = sub.shape
    # 计算与理想 3 环模板的相关性（使用积分图加速）
    # 模板尺寸按图像宽度缩放（1920 宽图下外白约占 width*0.054）
    scale = gray.shape[1] / float(WIDTH)
    r_out = max(6, int(round(48 * scale)))
    r_mid = max(4, int(round(32 * scale)))
    r_in = max(2, int(round(12 * scale)))

    # 积分图
    integ = np.pad(sub.astype(np.float64), ((1, 0), (1, 0)), mode="constant").cumsum(axis=0).cumsum(axis=1)

    def box_mean(rad: int) -> np.ndarray:
        y_hi = integ[2 * rad :, 2 * rad :]
        y_lo = integ[: -2 * rad, : -2 * rad]
        y_tr = integ[: -2 * rad, 2 * rad :]
        y_bl = integ[2 * rad :, : -2 * rad]
        area = float((2 * rad) ** 2)
        return (y_hi - y_tr - y_bl + y_lo) / area

    # 统一裁至最大核有效区
    m_out = box_mean(r_out)
    d1 = r_out - r_mid
    d2 = r_out - r_in
    m_mid = box_mean(r_mid)[d1 : d1 + m_out.shape[0], d1 : d1 + m_out.shape[1]]
    m_in = box_mean(r_in)[d2 : d2 + m_out.shape[0], d2 : d2 + m_out.shape[1]]

    # 靶标特征：白外环 - 黑中环 + 白内芯 高峰（即 (m_out - m_mid) + (m_in - m_mid)）
    score = (m_in - m_mid) * 1.4 + (m_out - m_mid) * 0.8
    iy, ix = np.unravel_index(np.argmax(score), score.shape)
    cy = qy0 + iy + r_out
    cx = qx0 + ix + r_out

    # 在中心内芯窗口取高亮度加权质心（亚像素精度）
    wr = max(3, r_in)
    win = gray[max(0, cy - wr) : cy + wr + 1, max(0, cx - wr) : cx + wr + 1]
    thr = win.min() + (win.max() - win.min()) * 0.55
    weights = np.clip(win - thr, 0.0, None)
    if weights.sum() > 0:
        ys, xs = np.mgrid[max(0, cy - wr) : cy + wr + 1, max(0, cx - wr) : cx + wr + 1]
        rcx = float((xs * weights).sum() / weights.sum())
        rcy = float((ys * weights).sum() / weights.sum())
        return rcx, rcy
    return float(cx), float(cy)


def solve_perspective_coeffs(src_pts, dst_pts):
    """求解从输出图 (x,y) 到输入图 (X,Y) 的 8 参数 PIL.Image.PERSPECTIVE 映射矩阵。"""
    matrix = []
    for (x, y), (X, Y) in zip(dst_pts, src_pts):
        matrix.append([x, y, 1, 0, 0, 0, -X * x, -X * y])
        matrix.append([0, 0, 0, x, y, 1, -Y * x, -Y * y])
    a = np.asarray(matrix, dtype=np.float64)
    b = np.asarray(src_pts, dtype=np.float64).reshape(8)
    res = np.linalg.solve(a, b)
    return tuple(res.tolist())


def sample_photo(photo_path: Path, json_out: Path | None, debug_out: Path | None) -> dict:
    im = Image.open(photo_path).convert("RGB")
    # 降采样到 ~1600 宽快速精确寻找靶标，然后把坐标映射回原图
    scale_detect = min(1.0, 1600.0 / im.width)
    det_w = int(round(im.width * scale_detect))
    det_h = int(round(im.height * scale_detect))
    det_gray = np.asarray(im.resize((det_w, det_h), Image.Resampling.BILINEAR).convert("L"), dtype=np.float32)

    hw, hh = det_w // 2, det_h // 2
    quads = [
        (0, 0, hw, hh),
        (hw, 0, det_w, hh),
        (hw, hh, det_w, det_h),
        (0, hh, hw, det_h),
    ]
    found_pts = []
    for q in quads:
        px, py = find_marker_in_quadrant(det_gray, *q)
        found_pts.append((px / scale_detect, py / scale_detect))

    coeffs = solve_perspective_coeffs(found_pts, MARKERS)
    warped = im.transform((WIDTH, HEIGHT), Image.Transform.PERSPECTIVE, coeffs, Image.Resampling.BILINEAR)
    w_arr = np.asarray(warped, dtype=np.float32)

    ref_patches = build_96_patches()
    samples = []
    for idx, ref_rgb in enumerate(ref_patches):
        x0, y0, x1, y1 = grid_rect_for_idx(idx)
        # 仅取色块中心 44%x44%，避免边缘眩光或色散污染
        mx = int(round((x1 - x0) * 0.28))
        my = int(round((y1 - y0) * 0.28))
        roi = w_arr[y0 + my : y1 - my, x0 + mx : x1 - mx]
        rgb = roi.mean(axis=(0, 1))
        std = roi.std(axis=(0, 1)).mean()
        R, G, B = float(rgb[0]), float(rgb[1]), float(rgb[2])
        Y = 0.299 * R + 0.587 * G + 0.114 * B
        Cb = -0.168736 * R - 0.331264 * G + 0.5 * B
        Cr = 0.5 * R - 0.418688 * G - 0.081312 * B
        samples.append({
            "idx": idx,
            "ref_rgb": list(ref_rgb),
            "meas_rgb": [round(R, 2), round(G, 2), round(B, 2)],
            "meas_ycbcr": [round(Y, 2), round(Cb, 2), round(Cr, 2)],
            "roi_std": round(float(std), 2),
        })

    if debug_out is not None:
        dbg = warped.copy()
        draw = ImageDraw.Draw(dbg)
        for mx, my in MARKERS:
            draw.ellipse([mx - 12, my - 12, mx + 12, my + 12], outline=(0, 255, 0), width=3)
        for idx in range(96):
            x0, y0, x1, y1 = grid_rect_for_idx(idx)
            mx = int(round((x1 - x0) * 0.28))
            my = int(round((y1 - y0) * 0.28))
            draw.rectangle([x0 + mx, y0 + my, x1 - mx, y1 - my], outline=(0, 255, 0), width=2)
        debug_out.parent.mkdir(parents=True, exist_ok=True)
        dbg.save(debug_out, quality=92)

    result = {
        "photo": str(photo_path),
        "markers_px": [[round(x, 2), round(y, 2)] for x, y in found_pts],
        "mean_roi_std": round(float(np.mean([s["roi_std"] for s in samples])), 3),
        "samples": samples,
    }
    if json_out is not None:
        json_out.parent.mkdir(parents=True, exist_ok=True)
        json_out.write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(
        f"OK sampled {photo_path.name}: markers={result['markers_px']}, "
        f"mean_roi_std={result['mean_roi_std']}"
    )
    return result


def sample_arw_cam_wb(
    arw_path: Path,
    markers_px: list[list[float]] | list[tuple[float, float]],
    ref_jpg_size: tuple[int, int] | None = None,
    ref_jpg_path: Path | None = None,
) -> np.ndarray:
    """从 ARW 提取与 16:9 实拍 JPG 像素对齐的线性去马赛克 + 相机白平衡 RGB (96, 3), 归一化到 [0, 1]。"""
    import rawpy

    with rawpy.imread(str(arw_path)) as raw:
        lin16 = raw.postprocess(
            output_color=rawpy.ColorSpace.raw,
            gamma=(1, 1),
            no_auto_bright=True,
            use_camera_wb=True,
            output_bps=16,
            demosaic_algorithm=rawpy.DemosaicAlgorithm.AHD,
        )
        det8 = raw.postprocess(
            output_color=rawpy.ColorSpace.sRGB,
            use_camera_wb=True,
            output_bps=8,
            demosaic_algorithm=rawpy.DemosaicAlgorithm.LINEAR,
        )

    h_raw, w_raw, _ = lin16.shape
    if ref_jpg_path is not None:
        jpg_im = Image.open(ref_jpg_path).convert("RGB")
        w_jpg, h_jpg = jpg_im.size
        ref_g = np.asarray(jpg_im.convert("L"), dtype=np.float32)[::8, ::8]
        det_g = np.asarray(Image.fromarray(det8).convert("L"), dtype=np.float32)
        cx0, cy0 = (w_raw - w_jpg) // 2, (h_raw - h_jpg) // 2
        best_dx, best_dy, best_err = 0, 0, 1e18
        for dy in range(-24, 25, 2):
            for dx in range(-24, 25, 2):
                sub = det_g[cy0 + dy : cy0 + dy + h_jpg : 8, cx0 + dx : cx0 + dx + w_jpg : 8]
                if sub.shape != ref_g.shape:
                    continue
                err = float(np.mean(np.abs(sub - ref_g)))
                if err < best_err:
                    best_err = err
                    best_dx, best_dy = dx, dy
        ox, oy = cx0 + best_dx, cy0 + best_dy
    else:
        w_jpg, h_jpg = ref_jpg_size if ref_jpg_size is not None else (w_raw, h_raw)
        ox, oy = (w_raw - w_jpg) // 2, (h_raw - h_jpg) // 2

    lin_crop = lin16[oy : oy + h_jpg, ox : ox + w_jpg].astype(np.float32) / 65535.0
    found_pts = [(float(x), float(y)) for x, y in markers_px]
    coeffs = solve_perspective_coeffs(found_pts, MARKERS)

    ch_warped = []
    for c in range(3):
        im_c = Image.fromarray(lin_crop[..., c], mode="F")
        w_c = im_c.transform((WIDTH, HEIGHT), Image.Transform.PERSPECTIVE, coeffs, Image.Resampling.BILINEAR)
        ch_warped.append(np.asarray(w_c, dtype=np.float64))
    warped_lin = np.stack(ch_warped, axis=-1)

    patches_lin = np.zeros((96, 3), dtype=np.float64)
    for idx in range(96):
        x0, y0, x1, y1 = grid_rect_for_idx(idx)
        mx = int(round((x1 - x0) * 0.28))
        my = int(round((y1 - y0) * 0.28))
        roi = warped_lin[y0 + my : y1 - my, x0 + mx : x1 - mx]
        patches_lin[idx] = roi.mean(axis=(0, 1))
    return patches_lin


def main() -> int:
    parser = argparse.ArgumentParser(description="ZV-E10 Phase 2 标定靶图生成与自动采样工具")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_gen = sub.add_parser("generate", help="生成 1920x1080 96色块定位靶图")
    p_gen.add_argument(
        "--out",
        type=Path,
        default=Path(__file__).resolve().parent / "calibration_target_1920x1080.png",
    )

    p_smp = sub.add_parser("sample", help="对实拍靶图做透视矫正并采样 96 个色块")
    p_smp.add_argument("photo", type=Path)
    p_smp.add_argument("--json", type=Path, default=None)
    p_smp.add_argument("--debug-img", type=Path, default=None)

    args = parser.parse_args()
    if args.cmd == "generate":
        generate_target(args.out)
        return 0
    if args.cmd == "sample":
        sample_photo(args.photo, args.json, args.debug_img)
        return 0
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
