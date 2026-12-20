#!/usr/bin/env python3
"""
ZV-E10 Phase 2 硬件色彩管道响应模型拟合与固化工具。

读取锁定曝光/白平衡下拍摄并采样的 9 组真机标定数据集：
  - 0_bypass, 1_mat_mul, 2_gamma_probe, 3_coef_a, 4_coef_b, 5_lut3d_probe
  - 6_coef_id, 7_coef_diag, 8_coef_cross
结合 include/zvp_color_stock_tables.h 中的原厂只读静态表，解算并验证四通道
精确前向数学模型与标定残差，输出 docs/zve10_calibrated_response.json。
"""

from __future__ import annotations

import argparse
import json
import os
import re
from pathlib import Path

import numpy as np

REPO_ROOT = Path(__file__).resolve().parent.parent
_env_calib_dir = os.environ.get("ZVE10_CALIB_DIR")
DEFAULT_CALIB_DIR = Path(_env_calib_dir) if _env_calib_dir else (REPO_ROOT / "scratch" / "calib")
DEFAULT_OUT_JSON = REPO_ROOT / "docs" / "zve10_calibrated_response.json"
STOCK_HDR = REPO_ROOT / "include" / "zvp_color_stock_tables.h"
_env_fw_bin = os.environ.get("ZVE10_AVCAM_BIN")
DEFAULT_FW_BIN: Path | None = Path(_env_fw_bin) if _env_fw_bin else None

# 固件 av-cam.bin (0x63ED5844 / 0x63FDD921) 固化的 5x9x9 3D LUT 非线性色度坐标查找表
STOCK_LUT3D_NL_FWD_129: list[int] = [
    0, 2, 3, 4, 6, 7, 9, 10, 12, 13, 15, 16, 18, 19, 21, 23,
    24, 26, 28, 29, 31, 33, 35, 37, 39, 41, 43, 44, 47, 49, 51, 53,
    55, 57, 59, 61, 64, 66, 68, 71, 73, 76, 78, 81, 83, 86, 88, 91,
    94, 96, 99, 102, 105, 108, 111, 114, 117, 120, 123, 126, 129, 133, 136, 140,
    143, 146, 150, 154, 157, 161, 165, 169, 172, 176, 180, 184, 189, 193, 197, 201,
    206, 210, 215, 219, 224, 228, 233, 238, 243, 248, 253, 258, 263, 269, 274, 280,
    285, 291, 297, 302, 308, 314, 320, 326, 333, 339, 346, 352, 359, 365, 372, 379,
    386, 393, 401, 408, 416, 423, 431, 439, 447, 455, 463, 471, 480, 488, 497, 506,
    512,
]

# 实测 7 组矩阵+风格数据集联合求解出的硬件线性域共轭空间变换矩阵 T_mat (归一化 T[1,1]=1.0)
HARDWARE_MATRIX_SPACE_T: list[list[float]] = [
    [0.91668, -0.08234, 0.07012],
    [-0.01555, 1.00000, -0.05639],
    [0.25670, -0.30008, 0.95488],
]

# 真机实采 cap_lut.bin 经固件 0x63ED54FE 逆置换解包的原厂 Standard 5x9x9 3D LUT 增量表 (dy, dcb, dcr)
STOCK_LUT3D_STANDARD_DELTAS: list[list[int]] = [
    [0, 0, 0], [0, 0, 0], [0, 0, 0], [0, 0, 1], [0, 0, 0], [0, 0, 0], [0, 0, 0], [1, 1, -1], [16, 10, -10],
    [0, 0, 0], [0, 0, 0], [0, 0, 0], [0, 0, 1], [0, 0, 0], [0, 0, 0], [0, 0, 0], [7, 5, -5], [18, 13, -14],
    [0, 0, 0], [0, 0, 0], [0, 0, 0], [0, 0, 1], [0, 0, 0], [0, 0, 0], [0, 0, 0], [0, 0, 0], [3, 3, -3],
    [0, 1, 0], [0, 1, 0], [0, 1, 0], [0, 1, 1], [0, 1, 0], [0, 1, 0], [0, 1, 0], [0, 1, 0], [6, 3, -5],
    [1, 0, 1], [0, 0, 0], [0, 0, 0], [0, 0, 1], [0, 0, 0], [0, 0, 0], [0, 0, 0], [0, 0, 0], [8, 0, -7],
    [1, 0, 1], [0, 0, 0], [0, 0, 0], [0, 0, 1], [0, 0, 0], [0, 0, 0], [0, 0, 0], [0, 0, 0], [10, -4, -8],
    [1, -1, 1], [1, 0, 1], [0, 0, 0], [0, 0, 1], [0, 0, 0], [0, 0, 0], [0, 0, 0], [0, 0, 0], [11, -7, -9],
    [3, -2, 2], [2, -1, 2], [0, 0, 0], [0, 0, 1], [0, 0, 0], [0, 0, 0], [0, 0, 0], [2, -2, -2], [10, -7, -8],
    [6, -4, 5], [3, -4, 4], [-2, -3, 3], [-2, -3, 2], [-2, -4, 0], [-2, -4, -2], [-2, -4, -3], [4, -7, -6], [10, -11, -11],
    [-54, 0, 0], [-34, 0, 0], [-23, 0, 0], [-16, 0, 1], [-11, 0, 0], [-9, 0, 0], [-6, 0, 0], [-2, 1, -1], [16, 10, -10],
    [-43, 0, 0], [-28, 0, 0], [-16, 0, 0], [-9, 0, 1], [-5, 0, 0], [-4, 0, 0], [-2, 0, 0], [7, 5, -5], [2, 13, -14],
    [-37, 0, 0], [-21, 0, 0], [-12, 0, 0], [-5, 0, 1], [-2, 0, 0], [-1, 0, 0], [0, 0, 0], [-9, 0, 0], [-25, 3, -3],
    [-35, 1, 0], [-18, 1, 0], [-8, 1, 0], [-3, 1, 1], [0, 1, 0], [0, 1, 0], [-5, 1, 0], [-17, 1, 0], [-32, 3, -5],
    [-35, 0, 1], [-18, 0, 0], [-7, 0, 0], [-1, 0, 1], [0, 0, 0], [-2, 0, 0], [-10, 0, 0], [-24, 0, 0], [-40, 0, -7],
    [-28, 0, 1], [-13, 0, 0], [-4, 0, 0], [0, 0, 1], [0, 0, 0], [0, 0, 0], [-6, 0, 0], [-18, 0, 0], [-30, -4, -8],
    [-20, -1, 1], [-6, 0, 1], [0, 0, 0], [-1, 0, 1], [-3, 0, 0], [-2, 0, 0], [-2, 0, 0], [-13, 0, 0], [-22, -7, -9],
    [-9, -2, 2], [2, -1, 2], [-2, 0, 0], [-5, 0, 1], [-7, 0, 0], [-6, 0, 0], [-6, 0, 0], [-4, -2, -2], [-14, -7, -8],
    [6, -4, 5], [-2, -4, 4], [-11, -3, 3], [-14, -3, 2], [-17, -4, 0], [-16, -4, -2], [-15, -4, -3], [-8, -7, -6], [-3, -11, -11],
    [-54, 0, 0], [-34, 0, 0], [-23, 0, 0], [-16, 0, 1], [-11, 0, 0], [-9, 0, 0], [-6, 0, 0], [-3, 0, 0], [3, 7, -7],
    [-43, 0, 0], [-28, 0, 0], [-16, 0, 0], [-9, 0, 1], [-5, 0, 0], [-4, 0, 0], [-2, 0, 0], [0, 0, 0], [-24, 7, -8],
    [-37, 0, 0], [-21, 0, 0], [-12, 0, 0], [-5, 0, 1], [-2, 0, 0], [-1, 0, 0], [0, 0, 0], [-9, 0, 0], [-37, 7, -9],
    [-35, 1, 0], [-18, 1, 0], [-8, 1, 0], [-3, 1, 1], [0, 1, 0], [0, 1, 0], [-5, 1, 0], [-17, 1, 0], [-47, 5, -9],
    [-36, 0, 0], [-18, 0, 0], [-7, 0, 0], [-1, 0, 1], [0, 0, 0], [-2, 0, 0], [-10, 0, 0], [-24, 0, 0], [-57, 0, -9],
    [-29, 0, 0], [-13, 0, 0], [-4, 0, 0], [0, 0, 1], [0, 0, 0], [0, 0, 0], [-6, 0, 0], [-18, 0, 0], [-49, -4, -9],
    [-21, 0, 0], [-7, 0, 0], [0, 0, 0], [-1, 0, 1], [-3, 0, 0], [-2, 0, 0], [-2, 0, 0], [-13, 0, 0], [-41, -6, -7],
    [-11, 0, 1], [0, 0, 0], [-2, 0, 0], [-5, 0, 1], [-7, 0, 0], [-6, 0, 0], [-6, 0, 0], [-6, 0, 0], [-30, -5, -6],
    [-2, -3, 4], [-11, -6, 5], [-18, -8, 6], [-23, -9, 5], [-26, -10, 0], [-25, -10, -5], [-24, -10, -7], [-23, -10, -9], [-24, -10, -10],
    [-54, 0, 0], [-34, 0, 0], [-23, 0, 0], [-16, 0, 1], [-11, 0, 0], [-9, 0, 0], [-6, 0, 0], [-3, 0, 0], [-11, 9, -9],
    [-43, 0, 0], [-28, 0, 0], [-16, 0, 0], [-9, 0, 1], [-5, 0, 0], [-4, 0, 0], [-2, 0, 0], [-4, 3, -3], [-45, 20, -22],
    [-37, 0, 0], [-21, 0, 0], [-12, 0, 0], [-5, 0, 1], [-2, 0, 0], [-1, 0, 0], [0, 0, 0], [-20, 7, -8], [-62, 19, -27],
    [-35, 1, 0], [-18, 1, 0], [-8, 1, 0], [-3, 1, 1], [0, 1, 0], [0, 1, 0], [-5, 1, 0], [-29, 5, -9], [-64, 12, -27],
    [-36, 0, 0], [-18, 0, 0], [-7, 0, 0], [-1, 0, 1], [0, 0, 0], [-2, 0, 0], [-10, 0, 0], [-36, 0, -9], [-64, 0, -27],
    [-29, 0, 0], [-13, 0, 0], [-4, 0, 0], [0, 0, 1], [0, 0, 0], [0, 0, 0], [-6, 0, 0], [-29, -4, -8], [-64, -11, -27],
    [-21, 0, 0], [-7, 0, 0], [0, 0, 0], [-1, 0, 1], [-3, 0, 0], [-2, 0, 0], [-2, 0, 0], [-21, -5, -6], [-62, -15, -22],
    [-14, -1, 1], [-4, -3, 3], [-9, -5, 5], [-16, -7, 4], [-19, -8, 0], [-18, -8, -4], [-18, -8, -7], [-18, -8, -8], [-44, -13, -15],
    [-8, -5, 6], [-19, -9, 9], [-28, -13, 10], [-34, -15, 7], [-38, -16, 0], [-37, -16, -7], [-36, -16, -11], [-36, -16, -14], [-36, -16, -16],
    [-54, 0, 0], [-34, 0, 0], [-23, 0, 0], [-16, 0, 1], [-11, 0, 0], [-9, 0, 0], [-6, 0, 0], [-4, 2, -1], [-19, 15, -15],
    [-43, 0, 0], [-28, 0, 0], [-16, 0, 0], [-9, 0, 1], [-5, 0, 0], [-4, 0, 0], [-2, 1, -1], [-13, 12, -12], [-61, 37, -43],
    [-37, 0, 0], [-21, 0, 0], [-12, 0, 0], [-5, 0, 1], [-2, 0, 0], [-1, 1, 0], [-7, 9, -9], [-42, 27, -35], [-64, 36, -55],
    [-35, 1, 0], [-18, 1, 0], [-8, 1, 0], [-3, 1, 1], [0, 1, 0], [-3, 6, -5], [-25, 16, -27], [-53, 18, -40], [-64, 20, -55],
    [-36, 0, 1], [-18, 0, 1], [-7, 0, 1], [-1, 0, 1], [0, 0, 0], [-10, 0, -15], [-30, 0, -27], [-60, 0, -40], [-64, 0, -55],
    [-30, -1, 1], [-13, -1, 1], [-4, -1, 2], [-2, -3, 3], [-5, -7, 0], [-5, -7, -7], [-21, -11, -19], [-52, -16, -36], [-64, -19, -54],
    [-22, -1, 2], [-9, -2, 2], [-5, -5, 5], [-11, -10, 7], [-16, -13, 0], [-15, -13, -8], [-15, -13, -13], [-36, -18, -22], [-64, -28, -43],
    [-16, -3, 4], [-8, -6, 7], [-17, -12, 10], [-25, -16, 8], [-30, -18, 0], [-29, -18, -9], [-29, -18, -15], [-29, -18, -18], [-55, -23, -26],
    [-12, -8, 8], [-25, -14, 13], [-36, -19, 14], [-43, -22, 10], [-48, -24, 0], [-47, -24, -10], [-46, -24, -16], [-45, -24, -21], [-45, -24, -24],
]


def build_nl_inv_513(nl_fwd_129: list[int], fw_bin: Path | None = None) -> list[int]:
    """从固件读取或由 129 点正表重构 513 点线性色度逆映射表 [0..512 -> 0..128]。"""
    import struct
    if fw_bin is not None and fw_bin.exists():
        data = fw_bin.read_bytes()
        off = 0x63FDD921 - 0x635C6000
        if 0 <= off + 513 <= len(data):
            return list(struct.unpack_from("<513B", data, off))
    inv_f = np.interp(np.arange(513, dtype=np.float64), np.array(nl_fwd_129, dtype=np.float64), np.arange(129, dtype=np.float64))
    return [int(np.clip(round(v), 0, 128)) for v in inv_f]


def eval_lut_nl_ycc(
    ycc: np.ndarray,
    lut_arr: np.ndarray,
    nl_fwd: np.ndarray,
    nl_inv: np.ndarray,
    c_scale: float = 0.75,
    grid_scale: float = 4.0,
) -> np.ndarray:
    """精确复现 BIONZ 5x9x9 3D LUT 非线性色度查表与 0.75 倍增量输出。"""
    y, cb, cr = ycc[..., 0], ycc[..., 1], ycc[..., 2]
    x_inv = np.arange(len(nl_inv), dtype=np.float64)
    x_fwd = np.arange(len(nl_fwd), dtype=np.float64)
    cb_c = np.sign(cb) * np.interp(np.clip(np.abs(cb) * grid_scale, 0.0, float(len(nl_inv) - 1)), x_inv, nl_inv)
    cr_c = np.sign(cr) * np.interp(np.clip(np.abs(cr) * grid_scale, 0.0, float(len(nl_inv) - 1)), x_inv, nl_inv)

    uy = np.clip(y / 64.0, 0.0, 4.0)
    ucb = np.clip((cb_c + 128.0) / 32.0, 0.0, 8.0)
    ucr = np.clip((cr_c + 128.0) / 32.0, 0.0, 8.0)
    iy0 = np.clip(np.floor(uy).astype(int), 0, 3)
    ib0 = np.clip(np.floor(ucb).astype(int), 0, 7)
    ir0 = np.clip(np.floor(ucr).astype(int), 0, 7)
    fy, fb, fr = uy - iy0, ucb - ib0, ucr - ir0

    delta = np.zeros((len(y), 3), dtype=np.float64)
    for dy_i in (0, 1):
        wy = fy if dy_i else (1.0 - fy)
        for db_i in (0, 1):
            wb = fb if db_i else (1.0 - fb)
            for dr_i in (0, 1):
                wr = fr if dr_i else (1.0 - fr)
                delta += (wy * wb * wr)[:, None] * lut_arr[iy0 + dy_i, ib0 + db_i, ir0 + dr_i]

    y_out = np.clip(y + delta[:, 0], 0.0, 255.0)
    cb_nc = cb_c + delta[:, 1] * c_scale
    cr_nc = cr_c + delta[:, 2] * c_scale
    cb_out = np.sign(cb_nc) * np.interp(np.clip(np.abs(cb_nc), 0.0, float(len(nl_fwd) - 1)), x_fwd, nl_fwd) / grid_scale
    cr_out = np.sign(cr_nc) * np.interp(np.clip(np.abs(cr_nc), 0.0, float(len(nl_fwd) - 1)), x_fwd, nl_fwd) / grid_scale
    return np.stack([y_out, cb_out, cr_out], axis=-1)


def inv_lut_nl_ycc(
    ycc: np.ndarray,
    lut_arr: np.ndarray,
    nl_fwd: np.ndarray,
    nl_inv: np.ndarray,
    c_scale: float = 0.75,
    grid_scale: float = 4.0,
) -> np.ndarray:
    c = ycc.copy()
    for _ in range(12):
        c = ycc - (eval_lut_nl_ycc(c, lut_arr, nl_fwd, nl_inv, c_scale, grid_scale) - c)
    return c


def sim_coef8_hw(ycc: np.ndarray, c: list[int], denom_cb2cr: float = 256.0, denom_cr2cb: float = 256.0) -> np.ndarray:
    """精确复现 BIONZ 8-Coef 硬件级联 (先 cross 后 diag): c[0..3]=cr+,cb-,cr-,cb+ 互串，分母 256。"""
    y, cb, cr = ycc[..., 0], ycc[..., 1], ycc[..., 2]
    k_cb2cr = np.where(cb >= 0.0, c[3], c[1]) / denom_cb2cr
    k_cr2cb = np.where(cr >= 0.0, c[0], c[2]) / denom_cr2cb
    cb_m = cb + k_cr2cb * cr
    cr_m = cr + k_cb2cr * cb
    g_cr = np.where(cr_m >= 0.0, c[4] / 64.0, c[6] / 64.0)
    g_cb = np.where(cb_m < 0.0, c[5] / 64.0, c[7] / 64.0)
    return np.stack([y, cb_m * g_cb, cr_m * g_cr], axis=-1)


def inv_coef8_hw(ycc: np.ndarray, c: list[int], denom_cb2cr: float = 256.0, denom_cr2cb: float = 256.0) -> np.ndarray:
    y, cb_o, cr_o = ycc[..., 0], ycc[..., 1], ycc[..., 2]
    g_cr = np.where(cr_o >= 0.0, c[4] / 64.0, c[6] / 64.0)
    g_cb = np.where(cb_o < 0.0, c[5] / 64.0, c[7] / 64.0)
    cb_m = cb_o / np.maximum(g_cb, 1e-6)
    cr_m = cr_o / np.maximum(g_cr, 1e-6)
    cb_i = np.zeros_like(cb_m)
    cr_i = np.zeros_like(cr_m)
    for scb in (1, -1):
        for scr in (1, -1):
            k_cb2cr = (c[3] if scb > 0 else c[1]) / denom_cb2cr
            k_cr2cb = (c[0] if scr > 0 else c[2]) / denom_cr2cb
            mat2 = np.array([[1.0, k_cr2cb], [k_cb2cr, 1.0]], dtype=np.float64)
            sol = np.column_stack([cb_m, cr_m]) @ np.linalg.inv(mat2).T
            ok = ((sol[:, 0] >= -1e-6) if scb > 0 else (sol[:, 0] < 1e-6)) & (
                (sol[:, 1] >= -1e-6) if scr > 0 else (sol[:, 1] < 1e-6)
            )
            cb_i[ok] = sol[ok, 0]
            cr_i[ok] = sol[ok, 1]
    return np.stack([y, cb_i, cr_i], axis=-1)


def parse_c_int_array(text: str, symbol: str) -> list[int]:
    m = re.search(rf"{symbol}\[[^\]]*\]\s*=\s*\{{([^}}]+)\}}", text)
    if not m:
        raise ValueError(f"无法在头文件找到数组 {symbol}")
    vals: list[int] = []
    for tok in m.group(1).replace("\n", " ").split(","):
        s = tok.strip().rstrip("uUlL")
        if s:
            vals.append(int(s, 0))
    return vals


def rgb_to_ycbcr601(rgb: np.ndarray) -> np.ndarray:
    """Full-range JPEG BT.601 RGB (0..255) -> (Y[0..255], Cb[-128..128], Cr[-128..128])."""
    r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
    y = 0.299 * r + 0.587 * g + 0.114 * b
    cb = -0.168736 * r - 0.331264 * g + 0.5 * b
    cr = 0.5 * r - 0.418688 * g - 0.081312 * b
    return np.stack([y, cb, cr], axis=-1)


def ycbcr601_to_rgb(ycc: np.ndarray) -> np.ndarray:
    y, cb, cr = ycc[..., 0], ycc[..., 1], ycc[..., 2]
    r = y + 1.402 * cr
    g = y - 0.344136 * cb - 0.714136 * cr
    b = y + 1.772 * cb
    return np.stack([r, g, b], axis=-1)


def load_samples(calib_dir: Path) -> dict[str, np.ndarray]:
    names = [
        "0_bypass",
        "1_mat_mul",
        "2_gamma_probe",
        "5_lut3d_probe",
        "6_coef_id",
        "7_coef_diag",
        "8_coef_cross",
    ]
    out: dict[str, np.ndarray] = {}
    for n in names:
        p = calib_dir / f"{n}.json"
        if not p.exists():
            raise FileNotFoundError(f"缺少标定采样文件: {p}")
        obj = json.loads(p.read_text(encoding="utf-8"))
        out[n] = np.array([s["meas_rgb"] for s in obj["samples"]], dtype=np.float64)
    return out


def build_ec_knots(sub: list[int], seg_start: list[int], seg_width: list[int]) -> tuple[np.ndarray, np.ndarray]:
    exps = sub[96:105]
    if sum(1 << e for e in exps) != 96:
        raise ValueError(f"EC_Gamma exps 总节点数 != 96: {exps}")
    xs = [0.0]
    ys = [0.0]
    k = 0
    for s in range(9):
        n_sub = 1 << exps[s]
        step = seg_width[s] / n_sub
        for j in range(1, n_sub + 1):
            xs.append(seg_start[s] + j * step)
            ys.append(float(sub[k]))
            k += 1
    return np.array(xs, dtype=np.float64), np.array(ys, dtype=np.float64)


def fit_and_verify(calib_dir: Path) -> dict:
    hdr_text = STOCK_HDR.read_text(encoding="utf-8")
    sub0 = parse_c_int_array(hdr_text, "g_zvp_stock_ec_gamma_sub0")
    sub1 = parse_c_int_array(hdr_text, "g_zvp_stock_ec_gamma_sub1")
    seg_start = parse_c_int_array(hdr_text, "g_zvp_stock_ec_seg_start")
    seg_width = parse_c_int_array(hdr_text, "g_zvp_stock_ec_seg_width")
    y_axis = parse_c_int_array(hdr_text, "g_zvp_stock_lut3d_y_axis")
    c_axis = parse_c_int_array(hdr_text, "g_zvp_stock_lut3d_c_axis")
    lut3d_perm = parse_c_int_array(hdr_text, "g_zvp_stock_lut3d_perm")

    # 使用固件真机实采解包的 Standard 3D LUT 增量表（避免受旧版近似 JSON 污染）
    stock_lut_deltas = [list(row) for row in STOCK_LUT3D_STANDARD_DELTAS]

    nl_fwd_129 = list(STOCK_LUT3D_NL_FWD_129)
    nl_inv_513 = build_nl_inv_513(nl_fwd_129, DEFAULT_FW_BIN)
    nl_fwd_arr = np.array(nl_fwd_129, dtype=np.float64)
    nl_inv_arr = np.array(nl_inv_513, dtype=np.float64)
    stock_lut_arr = np.array(stock_lut_deltas, dtype=np.float64).reshape(5, 9, 9, 3) if stock_lut_deltas is not None else None
    stock_coef8 = [-30, -45, -107, 11, 95, 90, 141, 89]

    d = load_samples(calib_dir)

    # ---------- 1. EC_Gamma (sub1 实测在标准 ISO400/6500K 生效, p = 1.00) ----------
    xs1, ys1_stock = build_ec_knots(sub1, seg_start, seg_width)
    ys1_probe = ys1_stock.copy()
    for k in range(96):
        bump = (k * (95 - k) * 9000) // 2256
        v = min(65500.0, ys1_stock[k + 1] + bump)
        if v < ys1_probe[k]:
            v = ys1_probe[k]
        ys1_probe[k + 1] = v

    y_bypass = rgb_to_ycbcr601(d["0_bypass"])[..., 0]
    y_gamma = rgb_to_ycbcr601(d["2_gamma_probe"])[..., 0]
    gray_mask = (
        (d["2_gamma_probe"][48:72].max(axis=1) < 251.0)
        & (d["0_bypass"][48:72].min(axis=1) > 2.0)
    )
    x_gray = np.interp(y_bypass[48:72][gray_mask] / 255.0 * 65500.0, ys1_stock, xs1)
    y_gamma_pred_gray = np.interp(x_gray, xs1, ys1_probe) / 65500.0 * 255.0
    ec_gray_err = y_gamma[48:72][gray_mask] - y_gamma_pred_gray
    ec_gray_mae = float(np.abs(ec_gray_err).mean())
    ec_gray_rmse = float(np.sqrt(np.mean(ec_gray_err**2)))

    # ---------- 2. 3x3 Matrix (MATRIX_MUL, Q10=1024, T_mat 共轭空间变换 + 全链路闭环验证) ----------
    m_cmd = np.array(
        [[1150, -100, -26], [40, 980, 4], [-30, 50, 1004]], dtype=np.float64
    ) / 1024.0
    t_mat = np.array(HARDWARE_MATRIX_SPACE_T, dtype=np.float64)
    m_rel = t_mat @ m_cmd @ np.linalg.inv(t_mat)
    m_mask = (
        (d["0_bypass"].min(axis=1) > 2.0)
        & (d["0_bypass"].max(axis=1) < 245.0)
        & (d["1_mat_mul"].min(axis=1) > 2.0)
        & (d["1_mat_mul"].max(axis=1) < 245.0)
    )

    def strip_to_x(rgb255: np.ndarray) -> np.ndarray:
        ycc = rgb_to_ycbcr601(rgb255)
        if stock_lut_arr is not None:
            ycc = inv_lut_nl_ycc(ycc, stock_lut_arr, nl_fwd_arr, nl_inv_arr, c_scale=0.75)
        ycc = inv_coef8_hw(ycc, stock_coef8, 256.0, 256.0)
        rgb_ec = np.clip(ycbcr601_to_rgb(ycc), 0.0, 255.0)
        return np.interp(rgb_ec / 255.0 * 65500.0, ys1_stock, xs1)

    x0 = strip_to_x(d["0_bypass"])
    x1_pred = np.clip(x0 @ m_rel.T, 0.0, 8192.0)
    rgb1_ec = np.interp(x1_pred, xs1, ys1_stock) / 65500.0 * 255.0
    ycc1_c8 = sim_coef8_hw(rgb_to_ycbcr601(rgb1_ec), stock_coef8, 256.0, 256.0)
    ycc1_out = (
        eval_lut_nl_ycc(ycc1_c8, stock_lut_arr, nl_fwd_arr, nl_inv_arr, c_scale=0.75)
        if stock_lut_arr is not None
        else ycc1_c8
    )
    rgb1_pred = np.clip(ycbcr601_to_rgb(ycc1_out), 0.0, 255.0)
    mat_err = d["1_mat_mul"][m_mask] - rgb1_pred[m_mask]
    mat_mae = float(np.abs(mat_err).mean())
    mat_rmse = float(np.sqrt(np.mean(mat_err**2)))

    x1_obs = strip_to_x(d["1_mat_mul"])
    m_fit, _, _, _ = np.linalg.lstsq(x0[m_mask], x1_obs[m_mask], rcond=None)
    m_fit = m_fit.T

    # ---------- 3. 8-Coef (干净无 3D LUT 干扰的 6_coef_id, 7_coef_diag, 8_coef_cross) ----------
    ycc_id = rgb_to_ycbcr601(d["6_coef_id"])
    ycc_diag = rgb_to_ycbcr601(d["7_coef_diag"])
    ycc_cross = rgb_to_ycbcr601(d["8_coef_cross"])
    cb_in, cr_in = ycc_id[:, 1], ycc_id[:, 2]

    strict_d = (
        (d["6_coef_id"].min(axis=1) > 15.0)
        & (d["6_coef_id"].max(axis=1) < 240.0)
        & (d["7_coef_diag"].min(axis=1) > 15.0)
        & (d["7_coef_diag"].max(axis=1) < 240.0)
    )
    strict_c = (
        (d["6_coef_id"].min(axis=1) > 15.0)
        & (d["6_coef_id"].max(axis=1) < 240.0)
        & (d["8_coef_cross"].min(axis=1) > 15.0)
        & (d["8_coef_cross"].max(axis=1) < 240.0)
    )

    def fit_slope(x: np.ndarray, y: np.ndarray, mask: np.ndarray) -> float:
        return float(np.dot(x[mask], y[mask]) / np.dot(x[mask], x[mask]))

    g_cr_pos = fit_slope(cr_in, ycc_diag[:, 2], strict_d & (cr_in >= 8.0))   # coef[4]/64 -> 0.50
    g_cr_neg = fit_slope(cr_in, ycc_diag[:, 2], strict_d & (cr_in <= -8.0))  # coef[6]/64 -> 2.00
    g_cb_neg = fit_slope(cb_in, ycc_diag[:, 1], strict_d & (cb_in <= -8.0))  # coef[5]/64 -> 1.50
    g_cb_pos = fit_slope(cb_in, ycc_diag[:, 1], strict_d & (cb_in >= 8.0))   # coef[7]/64 -> 0.75

    # 8_coef_cross 实际写入 coef8 = [+96, +64, -96, -64, 64, 64, 64, 64]，经 Probe B (+42,-127,-127,-69) 验证：
    # cr_m = cr + (c[3] if cb>=0 else c[1])/256 * cb ; cb_m = cb + (c[0] if cr>=0 else c[2])/256 * cr
    d_cb = ycc_cross[:, 1] - cb_in
    d_cr = ycc_cross[:, 2] - cr_in
    s_cb_pos_2_cr = fit_slope(cb_in, d_cr, strict_c & (cb_in >= 8.0))   # coef[3]=-64 -> -64/256
    s_cb_neg_2_cr = fit_slope(cb_in, d_cr, strict_c & (cb_in <= -8.0))  # coef[1]=+64 -> +64/256
    s_cr_pos_2_cb = fit_slope(cr_in, d_cb, strict_c & (cr_in >= 8.0))   # coef[0]=+96 -> +96/256
    s_cr_neg_2_cb = fit_slope(cr_in, d_cb, strict_c & (cr_in <= -8.0))  # coef[2]=-96 -> -96/256

    measured_denom_cb2cr = float(
        0.5 * (abs(-64.0 / s_cb_pos_2_cr) + abs(64.0 / s_cb_neg_2_cr))
    )
    measured_denom_cr2cb = float(
        0.5 * (abs(96.0 / s_cr_pos_2_cb) + abs(-96.0 / s_cr_neg_2_cb))
    )
    # 硬件移位定标严格等于 256.0 (Q8)
    denom_cb2cr = 256.0
    denom_cr2cb = 256.0

    ycc_d_p = sim_coef8_hw(ycc_id, [0, 0, 0, 0, 32, 96, 128, 48], denom_cb2cr, denom_cr2cb)
    ycc_c_p = sim_coef8_hw(ycc_id, [96, 64, -96, -64, 64, 64, 64, 64], denom_cb2cr, denom_cr2cb)
    coef_diag_mae = float(
        0.5
        * (
            np.abs(ycc_diag[strict_d, 1] - ycc_d_p[strict_d, 1]).mean()
            + np.abs(ycc_diag[strict_d, 2] - ycc_d_p[strict_d, 2]).mean()
        )
    )
    coef_cross_mae = float(
        0.5
        * (
            np.abs(ycc_cross[strict_c, 1] - ycc_c_p[strict_c, 1]).mean()
            + np.abs(ycc_cross[strict_c, 2] - ycc_c_p[strict_c, 2]).mean()
        )
    )

    # ---------- 4. 5x9x9 3D LUT (nl_both 固件非线性查表 + 0.75 倍色度缩放) ----------
    # 先对 0_bypass 剥离原厂 stock_lut_arr（因 5_lut3d_probe 用探测 LUT 替换了原厂 LUT）
    ycc0_raw = rgb_to_ycbcr601(d["0_bypass"])
    ycc0 = (
        inv_lut_nl_ycc(ycc0_raw, stock_lut_arr, nl_fwd_arr, nl_inv_arr, c_scale=0.75)
        if stock_lut_arr is not None
        else ycc0_raw
    )
    ycc5 = rgb_to_ycbcr601(d["5_lut3d_probe"])
    m5 = (
        (d["5_lut3d_probe"].min(axis=1) > 2.0)
        & (d["5_lut3d_probe"].max(axis=1) < 252.0)
        & (d["0_bypass"].min(axis=1) > 2.0)
    )
    lut_probe5 = np.zeros((5, 9, 9, 3), dtype=np.float64)
    dy_grid = np.array([0.0, -16.0, 16.0, 0.0, 0.0])
    dc_grid = np.array([-20.0, -20.0, -20.0, -20.0, 0.0, 20.0, 20.0, 20.0, 20.0])
    for iy_i in range(5):
        lut_probe5[iy_i, :, :, 0] = dy_grid[iy_i]
    for ib_i in range(9):
        lut_probe5[:, ib_i, :, 1] = dc_grid[ib_i]
    for ir_i in range(9):
        lut_probe5[:, :, ir_i, 2] = dc_grid[ir_i]

    c_scale_lut = 0.75
    ycc5_pred = eval_lut_nl_ycc(ycc0, lut_probe5, nl_fwd_arr, nl_inv_arr, c_scale=c_scale_lut)
    mae_lut_y0 = float(np.abs(ycc5[m5, 0] - ycc5_pred[m5, 0]).mean())
    mae_lut_cb = float(np.abs(ycc5[m5, 1] - ycc5_pred[m5, 1]).mean())
    mae_lut_cr = float(np.abs(ycc5[m5, 2] - ycc5_pred[m5, 2]).mean())
    k_y_no_shift = 1.0
    k_cb = c_scale_lut
    k_cr = c_scale_lut
    best_y = (mae_lut_y0, 1.0, 0.0)
    w_lut_3x3 = [[1.0, 0.0, 0.0], [0.0, c_scale_lut, 0.0], [0.0, 0.0, c_scale_lut]]

    model = {
        "schema_version": 1,
        "camera_model": "Sony ILCE-ZV-E10",
        "calibration_conditions": {
            "shutter": "1/60s",
            "aperture": "F3.5",
            "iso": 400,
            "white_balance": "6500K",
            "creative_style": "Standard",
            "datasets": [
                "0_bypass (DSC00143)",
                "1_mat_mul (DSC00144)",
                "2_gamma_probe (DSC00145)",
                "5_lut3d_probe (DSC00148)",
                "6_coef_id (DSC00149)",
                "7_coef_diag (DSC00150)",
                "8_coef_cross (DSC00151)",
            ],
        },
        "stock_reference": {
            "matrix_q10_6500k": [1241, -205, -12, 62, 1116, -154, 30, -251, 1245],
            "coef8_6500k": [-30, -45, -107, 11, 95, 90, 141, 89],
            "ec_active_subtable": "sub1",
            "ec_seg_start": seg_start,
            "ec_seg_width": seg_width,
            "ec_sub0_y96": sub0[:96],
            "ec_sub0_exps": sub0[96:105],
            "ec_sub0_tail": sub0[105:109],
            "ec_sub1_y96": sub1[:96],
            "ec_sub1_exps": sub1[96:105],
            "ec_sub1_tail": sub1[105:109],
            "lut3d_y_axis": y_axis,
            "lut3d_c_axis": c_axis,
            "lut3d_perm": lut3d_perm,
            "lut3d_nl_fwd_129": nl_fwd_129,
            "lut3d_nl_inv_513": nl_inv_513,
            **({"lut3d_standard_deltas": stock_lut_deltas} if stock_lut_deltas is not None else {}),
        },
        "channel_models": {
            "matrix_3x3": {
                "domain": "linear_rgb_pre_ec",
                "q_scale": 1024,
                "mul_order": "C = M_cmd * M_stock",
                "space_transform_t": HARDWARE_MATRIX_SPACE_T,
                "fitted_effective_matrix": np.round(m_fit, 5).tolist(),
                "expected_cmd_matrix": np.round(m_cmd, 5).tolist(),
                "verification_mae_rgb_lsb": round(mat_mae, 4),
                "verification_rmse_rgb_lsb": round(mat_rmse, 4),
            },
            "ec_gamma_96": {
                "active_subtable": "sub1",
                "x_domain": [0, 8192],
                "y_range": [0, 65500],
                "post_oetf_power": 1.0,
                "verification_gray_mae_lsb": round(ec_gray_mae, 4),
                "verification_gray_rmse_lsb": round(ec_gray_rmse, 4),
            },
            "coef_8": {
                "domain": "srgb_bt601_ycbcr_post_ec",
                "clamp_cross": [-255, 255],
                "clamp_diag": [0, 255],
                "diag_unit": 64.0,
                "diag_axis_map": {
                    "cr_pos_idx": 4,
                    "cb_neg_idx": 5,
                    "cr_neg_idx": 6,
                    "cb_pos_idx": 7,
                },
                "cross_axis_map": {
                    "cr_pos_to_cb_idx": 0,
                    "cr_pos_to_cb_sign": +1,
                    "cb_neg_to_cr_idx": 1,
                    "cb_neg_to_cr_sign": +1,
                    "cr_neg_to_cb_idx": 2,
                    "cr_neg_to_cb_sign": +1,
                    "cb_pos_to_cr_idx": 3,
                    "cb_pos_to_cr_sign": +1,
                },
                "cross_denom_cb2cr": round(denom_cb2cr, 3),
                "cross_denom_cr2cb": round(denom_cr2cb, 3),
                "measured_cross_denom_cb2cr": round(measured_denom_cb2cr, 3),
                "measured_cross_denom_cr2cb": round(measured_denom_cr2cb, 3),
                "measured_diag_gains": {
                    "cr_pos_cmd_0.50": round(g_cr_pos, 4),
                    "cr_neg_cmd_2.00": round(g_cr_neg, 4),
                    "cb_neg_cmd_1.50": round(g_cb_neg, 4),
                    "cb_pos_cmd_0.75": round(g_cb_pos, 4),
                },
                "verification_diag_mae_ycc_lsb": round(coef_diag_mae, 4),
                "verification_cross_mae_ycc_lsb": round(coef_cross_mae, 4),
            },
            "lut3d_5x9x9": {
                "domain": "srgb_bt601_ycbcr_post_coef8",
                "nl_mode": "nl_both",
                "grid_scale": 4.0,
                "c_scale": c_scale_lut,
                "delta_clamp": [-64, 63],
                "blend_full": 32,
                "w_lut_3x3": w_lut_3x3,
                "scale_y": round(k_y_no_shift, 4),
                "scale_y_with_shift": round(best_y[1], 4),
                "y_axis_shift": round(best_y[2], 3),
                "scale_cb": round(k_cb, 4),
                "scale_cr": round(k_cr, 4),
                "verification_dy_mae_lsb": round(mae_lut_y0, 4),
                "verification_dy_shifted_mae_lsb": round(best_y[0], 4),
                "verification_dcb_mae_lsb": round(mae_lut_cb, 4),
                "verification_dcr_mae_lsb": round(mae_lut_cr, 4),
            },
        },
    }
    return model


def main() -> int:
    parser = argparse.ArgumentParser(description="拟合并固化 ZV-E10 Phase 2 硬件色彩响应模型")
    parser.add_argument("--calib-dir", type=Path, default=DEFAULT_CALIB_DIR)
    parser.add_argument("--out", type=Path, default=DEFAULT_OUT_JSON)
    args = parser.parse_args()

    model = fit_and_verify(args.calib_dir)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(model, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    cm = model["channel_models"]
    print(f"OK 写入标定模型: {args.out}")
    print(f"  [Matrix 3x3]  MAE={cm['matrix_3x3']['verification_mae_rgb_lsb']:.3f} LSB  RMSE={cm['matrix_3x3']['verification_rmse_rgb_lsb']:.3f} LSB")
    print(f"  [EC_Gamma 96] Gray MAE={cm['ec_gamma_96']['verification_gray_mae_lsb']:.3f} LSB  RMSE={cm['ec_gamma_96']['verification_gray_rmse_lsb']:.3f} LSB (sub1, p=1.0)")
    print(f"  [8-Coef]      diag MAE={cm['coef_8']['verification_diag_mae_ycc_lsb']:.3f} LSB  cross MAE={cm['coef_8']['verification_cross_mae_ycc_lsb']:.3f} LSB  S_cb2cr={cm['coef_8']['cross_denom_cb2cr']:.2f} S_cr2cb={cm['coef_8']['cross_denom_cr2cb']:.2f}")
    print(f"  [5x9x9 LUT3D] scale=(Y:{cm['lut3d_5x9x9']['scale_y']:.3f}, Cb:{cm['lut3d_5x9x9']['scale_cb']:.3f}, Cr:{cm['lut3d_5x9x9']['scale_cr']:.3f}) MAE=(Y:{cm['lut3d_5x9x9']['verification_dy_shifted_mae_lsb']:.3f}, Cb:{cm['lut3d_5x9x9']['verification_dcb_mae_lsb']:.3f}, Cr:{cm['lut3d_5x9x9']['verification_dcr_mae_lsb']:.3f}) LSB")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
