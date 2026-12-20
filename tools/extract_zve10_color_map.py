#!/usr/bin/env python3
"""
ZV-E10 av-cam.bin 逆向验证与原厂色彩表提取工具。

严格基于本机固件字节校验 VTable A (CC Cap)、VTable B (CC MonLV)、
EC_Gamma 目录表 (0x645f5c28)、3D LUT 置换表及段表，并生成：
  1. include/zvp_color_stock_tables.h
  2. docs/zve10_color_pipeline_map.md
"""

from __future__ import annotations

import argparse
import hashlib
import os
import struct
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
_env_bin = os.environ.get("ZVE10_AVCAM_BIN")
DEFAULT_BIN = Path(_env_bin) if _env_bin else Path("av-cam.bin")

FW_BASE = 0x635C6000
FW_EXPECTED_SIZE = 17289388
GOT_BASE = 0x64638120

VTABLE_A_VA = 0x645F0864
VTABLE_B_VA = 0x645F0884
EC_DIR_VA = 0x645F5C28

ADDR_IDENTITY_MAT = 0x63ED59FA
ADDR_LUT3D_PERM = 0x63ED54FE
ADDR_LUT3D_Y_AXIS = 0x63ED5828
ADDR_LUT3D_C_AXIS = 0x63ED5832
ADDR_EC_SEG_START = 0x63EE1D02
ADDR_EC_SEG_WIDTH = 0x63EE1D14
ADDR_EC_SUB0_REC = 0x63EAB400
ADDR_EC_SUB1_REC = 0x63EAB24C

EXPECTED_VTABLE_A = [
    (0, 0x645F0864, 0x63B2D70D),
    (1, 0x645F0868, 0x63DF093B),
    (2, 0x645F086C, 0x63DF09B9),
    (3, 0x645F0870, 0x63DF099B),
    (5, 0x645F0878, 0x63DF08E9),
    (6, 0x645F087C, 0x63DF0871),
    (7, 0x645F0880, 0x63DF084F),
]
EXPECTED_VTABLE_A_SKIP = (4, 0x645F0874, 0x63DF0A05)

EXPECTED_VTABLE_B = [
    # (vtable_b_slot, va, orig_fn, unique_hook_idx)
    (1, 0x645F0888, 0x63DF11B9, 10),
    (2, 0x645F088C, 0x63DF1165, 0),
    (3, 0x645F0890, 0x63DF1111, 1),
    (4, 0x645F0894, 0x63DF10A9, 2),
    (5, 0x645F0898, 0x63DF10A9, 2),
    (6, 0x645F089C, 0x63B2EB0D, 3),
    (7, 0x645F08A0, 0x63DF10A9, 2),
    (8, 0x645F08A4, 0x63B2EA81, 4),
    (9, 0x645F08A8, 0x63B2EA81, 4),
    (10, 0x645F08AC, 0x63B2E9ED, 5),
    (11, 0x645F08B0, 0x63B2E94D, 6),
    (16, 0x645F08C4, 0x63DF1069, 7),
    (17, 0x645F08C8, 0x63B2E895, 8),
    (18, 0x645F08CC, 0x63B2E9ED, 5),
    (19, 0x645F08D0, 0x63DF1111, 1),
    (21, 0x645F08D8, 0x63DF10A9, 2),
    (22, 0x645F08DC, 0x63DF1033, 9),
]

EXPECTED_UNIQUE_LIVE_ORIG = [
    0x63DF1165,
    0x63DF1111,
    0x63DF10A9,
    0x63B2EB0D,
    0x63B2EA81,
    0x63B2E9ED,
    0x63B2E94D,
    0x63DF1069,
    0x63B2E895,
    0x63DF1033,
    0x63DF11B9,
]


def va2off(va: int) -> int:
    off = va - FW_BASE
    if off < 0 or off >= FW_EXPECTED_SIZE:
        raise ValueError(f"VA 0x{va:08x} 超出固件范围")
    return off


def r32(data: bytes, va: int) -> int:
    return struct.unpack_from("<I", data, va2off(va))[0]


def verify_and_extract(bin_path: Path) -> dict:
    data = bin_path.read_bytes()
    if len(data) != FW_EXPECTED_SIZE:
        raise RuntimeError(f"固件大小不匹配: got {len(data)}, expected {FW_EXPECTED_SIZE}")

    sha256 = hashlib.sha256(data).hexdigest()

    # 1. 校验 VTable A (CC Cap)
    for slot, va, expected_fn in EXPECTED_VTABLE_A:
        actual = r32(data, va)
        if actual != expected_fn:
            raise RuntimeError(
                f"VTable A[{slot}] @ 0x{va:08x} 不匹配: got 0x{actual:08x}, expected 0x{expected_fn:08x}"
            )
    skip_slot, skip_va, skip_fn = EXPECTED_VTABLE_A_SKIP
    if r32(data, skip_va) != skip_fn:
        raise RuntimeError(
            f"VTable A[{skip_slot}] @ 0x{skip_va:08x} 不匹配: got 0x{r32(data, skip_va):08x}, expected 0x{skip_fn:08x}"
        )

    # 2. 校验 VTable B (CC MonLV)
    for slot, va, expected_fn, _uniq in EXPECTED_VTABLE_B:
        actual = r32(data, va)
        if actual != expected_fn:
            raise RuntimeError(
                f"VTable B[{slot}] @ 0x{va:08x} 不匹配: got 0x{actual:08x}, expected 0x{expected_fn:08x}"
            )

    # 3. 校验单位 3x3 矩阵
    id_mat = struct.unpack_from("<9h", data, va2off(ADDR_IDENTITY_MAT))
    if id_mat != (1024, 0, 0, 0, 1024, 0, 0, 0, 1024):
        raise RuntimeError(f"单位矩阵异常: {id_mat}")

    # 4. 校验 3D LUT 405 项置换表与轴表
    perm = struct.unpack_from("<405H", data, va2off(ADDR_LUT3D_PERM))
    if sorted(perm) != list(range(405)):
        raise RuntimeError("3D LUT 置换表不是 0..404 的全排列")
    y_axis = struct.unpack_from("<5h", data, va2off(ADDR_LUT3D_Y_AXIS))
    c_axis = struct.unpack_from("<9h", data, va2off(ADDR_LUT3D_C_AXIS))
    if y_axis != (0, 64, 128, 192, 256):
        raise RuntimeError(f"3D LUT Y 轴异常: {y_axis}")
    if c_axis != (-128, -96, -64, -32, 0, 32, 64, 96, 128):
        raise RuntimeError(f"3D LUT C 轴异常: {c_axis}")

    # 5. 校验 EC 9 段表
    ec_seg_start = struct.unpack_from("<9H", data, va2off(ADDR_EC_SEG_START))
    ec_seg_width = struct.unpack_from("<9H", data, va2off(ADDR_EC_SEG_WIDTH))
    if ec_seg_start != (0, 32, 64, 128, 256, 512, 1024, 2048, 4096):
        raise RuntimeError(f"EC 段起始表异常: {ec_seg_start}")
    if ec_seg_width != (32, 32, 64, 128, 256, 512, 1024, 2048, 4096):
        raise RuntimeError(f"EC 段宽表异常: {ec_seg_width}")

    # 6. 校验 EC_Gamma 72 项指针目录 (36 x 2)
    ec_dir = list(struct.unpack_from("<72I", data, va2off(EC_DIR_VA)))
    if ec_dir[0] != ADDR_EC_SUB0_REC or ec_dir[1] != ADDR_EC_SUB1_REC:
        raise RuntimeError(
            f"EC_dir[0..1] 异常: [0x{ec_dir[0]:08x}, 0x{ec_dir[1]:08x}]"
        )
    non_null_cnt = 0
    for idx, ptr in enumerate(ec_dir):
        if ptr == 0:
            continue
        non_null_cnt += 1
        rec = struct.unpack_from("<109I", data, va2off(ptr))
        exps = rec[96:105]
        knot_sum = sum(1 << e for e in exps)
        if knot_sum != 96:
            raise RuntimeError(
                f"EC_dir[{idx}] @ 0x{ptr:08x} exps 总和异常: {exps} -> sum={knot_sum}"
            )
        if rec[105] != 12:
            raise RuntimeError(f"EC_dir[{idx}] bit_depth != 12: {rec[105]}")

    sub0_rec = struct.unpack_from("<109I", data, va2off(ADDR_EC_SUB0_REC))
    sub1_rec = struct.unpack_from("<109I", data, va2off(ADDR_EC_SUB1_REC))

    return {
        "sha256": sha256,
        "size": len(data),
        "id_mat": id_mat,
        "perm": perm,
        "y_axis": y_axis,
        "c_axis": c_axis,
        "ec_seg_start": ec_seg_start,
        "ec_seg_width": ec_seg_width,
        "ec_dir": ec_dir,
        "ec_non_null_cnt": non_null_cnt,
        "sub0_rec": sub0_rec,
        "sub1_rec": sub1_rec,
    }


def fmt_c_array(vals, per_line: int, fmt: str) -> str:
    lines = []
    for i in range(0, len(vals), per_line):
        chunk = ", ".join(fmt.format(v) for v in vals[i : i + per_line])
        lines.append(f"    {chunk},")
    return "\n".join(lines)


def write_stock_header(info: dict, out_path: Path) -> None:
    cap_slot_idx = [s for s, _, _ in EXPECTED_VTABLE_A]
    cap_slot_vas = [va for _, va, _ in EXPECTED_VTABLE_A]
    cap_orig_fns = [fn for _, _, fn in EXPECTED_VTABLE_A]

    live_slot_idx = [s for s, _, _, _ in EXPECTED_VTABLE_B]
    live_slot_vas = [va for _, va, _, _ in EXPECTED_VTABLE_B]
    live_slot_orig = [fn for _, _, fn, _ in EXPECTED_VTABLE_B]
    live_slot_hook_idx = [h for _, _, _, h in EXPECTED_VTABLE_B]

    content = f"""#ifndef ZVP_COLOR_STOCK_TABLES_H
#define ZVP_COLOR_STOCK_TABLES_H

/*
 * 自动生成文件 — 由 tools/extract_zve10_color_map.py 基于本机 av-cam.bin 校验提取。
 * 请勿手工编辑；固件更新后请重新运行提取脚本校验。
 */

#include <stdint.h>

#define ZVP_COLOR_FW_BASE           0x{FW_BASE:08X}U
#define ZVP_COLOR_FW_SIZE           {info["size"]}U
#define ZVP_COLOR_FW_GOT_BASE       0x{GOT_BASE:08X}U
#define ZVP_COLOR_FW_SHA256         "{info["sha256"]}"

#define ZVP_COLOR_VTABLE_A_VA       0x{VTABLE_A_VA:08X}U
#define ZVP_COLOR_VTABLE_B_VA       0x{VTABLE_B_VA:08X}U
#define ZVP_COLOR_EC_DIR_VA         0x{EC_DIR_VA:08X}U

#define ZVP_COLOR_CAP_ACTIVE_SLOTS  {len(EXPECTED_VTABLE_A)}U
#define ZVP_COLOR_LIVE_ACTIVE_SLOTS {len(EXPECTED_VTABLE_B)}U
#define ZVP_COLOR_LIVE_UNIQUE_FNS   {len(EXPECTED_UNIQUE_LIVE_ORIG)}U
#define ZVP_COLOR_EC_DIR_SLOTS      72U
#define ZVP_COLOR_EC_REC_WORDS      109U
#define ZVP_COLOR_LUT3D_ENTRIES     405U

/* VTable A (CC_Cap) 7 个活跃槽位 */
static const uint8_t g_zvp_stock_cap_slot_idx[ZVP_COLOR_CAP_ACTIVE_SLOTS] = {{
{fmt_c_array(cap_slot_idx, 8, "{}")}
}};

static const uint32_t g_zvp_stock_cap_slot_vas[ZVP_COLOR_CAP_ACTIVE_SLOTS] = {{
{fmt_c_array(cap_slot_vas, 4, "0x{:08X}U")}
}};

static const uint32_t g_zvp_stock_cap_orig_fn[ZVP_COLOR_CAP_ACTIVE_SLOTS] = {{
{fmt_c_array(cap_orig_fns, 4, "0x{:08X}U")}
}};

/* VTable B (CC_MonLV) {len(EXPECTED_VTABLE_B)} 个活跃槽位（映射到 {len(EXPECTED_UNIQUE_LIVE_ORIG)} 个唯一原函数） */
static const uint8_t g_zvp_stock_live_slot_idx[ZVP_COLOR_LIVE_ACTIVE_SLOTS] = {{
{fmt_c_array(live_slot_idx, 8, "{}")}
}};

static const uint32_t g_zvp_stock_live_slot_vas[ZVP_COLOR_LIVE_ACTIVE_SLOTS] = {{
{fmt_c_array(live_slot_vas, 4, "0x{:08X}U")}
}};

static const uint32_t g_zvp_stock_live_slot_orig_fn[ZVP_COLOR_LIVE_ACTIVE_SLOTS] = {{
{fmt_c_array(live_slot_orig, 4, "0x{:08X}U")}
}};

static const uint8_t g_zvp_stock_live_slot_hook_idx[ZVP_COLOR_LIVE_ACTIVE_SLOTS] = {{
{fmt_c_array(live_slot_hook_idx, 8, "{}")}
}};

static const uint32_t g_zvp_stock_live_unique_orig[ZVP_COLOR_LIVE_UNIQUE_FNS] = {{
{fmt_c_array(EXPECTED_UNIQUE_LIVE_ORIG, 4, "0x{:08X}U")}
}};

/* CC 原厂 Q10 单位 3x3 色彩矩阵 (0x{ADDR_IDENTITY_MAT:08X}) */
static const int16_t g_zvp_stock_identity_mat3x3[9] = {{
{fmt_c_array(info["id_mat"], 9, "{}")}
}};

/* CC 3D LUT 5x9x9=405 项硬件置换表 (0x{ADDR_LUT3D_PERM:08X}) */
static const uint16_t g_zvp_stock_lut3d_perm[ZVP_COLOR_LUT3D_ENTRIES] = {{
{fmt_c_array(info["perm"], 12, "{:3d}")}
}};

/* CC 3D LUT Y 轴 (5 节点) 与 Cb/Cr 轴 (9 节点) */
static const int16_t g_zvp_stock_lut3d_y_axis[5] = {{
{fmt_c_array(info["y_axis"], 5, "{}")}
}};

static const int16_t g_zvp_stock_lut3d_c_axis[9] = {{
{fmt_c_array(info["c_axis"], 9, "{}")}
}};

/* EC_Gamma 9 段起始节点表与段宽表 */
static const uint16_t g_zvp_stock_ec_seg_start[9] = {{
{fmt_c_array(info["ec_seg_start"], 9, "{}")}
}};

static const uint16_t g_zvp_stock_ec_seg_width[9] = {{
{fmt_c_array(info["ec_seg_width"], 9, "{}")}
}};

/* EC_Gamma 36x2=72 项目录表原厂指针 (0x{EC_DIR_VA:08X}) */
static const uint32_t g_zvp_stock_ec_dir_orig[ZVP_COLOR_EC_DIR_SLOTS] = {{
{fmt_c_array(info["ec_dir"], 4, "0x{:08X}U")}
}};

/* Standard 默认 EC_Gamma 记录: sub=0 (0x{ADDR_EC_SUB0_REC:08X}) */
static const uint32_t g_zvp_stock_ec_gamma_sub0[ZVP_COLOR_EC_REC_WORDS] = {{
{fmt_c_array(info["sub0_rec"], 8, "{:5d}U")}
}};

/* Standard 默认 EC_Gamma 记录: sub=1 (0x{ADDR_EC_SUB1_REC:08X}) */
static const uint32_t g_zvp_stock_ec_gamma_sub1[ZVP_COLOR_EC_REC_WORDS] = {{
{fmt_c_array(info["sub1_rec"], 8, "{:5d}U")}
}};

#endif /* ZVP_COLOR_STOCK_TABLES_H */
"""
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(content, encoding="utf-8")


def write_pipeline_doc(info: dict, bin_path: Path, out_path: Path) -> None:
    rows_a = "\n".join(
        f"| `A[{s}]` | `0x{va:08X}` | `0x{fn:08X}` | `cap_thunks[{i}]` |"
        for i, (s, va, fn) in enumerate(EXPECTED_VTABLE_A)
    )
    rows_b = "\n".join(
        f"| `B[{s}]` | `0x{va:08X}` | `0x{fn:08X}` | `live_thunks[{h}]` |"
        for s, va, fn, h in EXPECTED_VTABLE_B
    )
    ec_non_null = [
        f"`[{i}] -> 0x{ptr:08X}`" for i, ptr in enumerate(info["ec_dir"]) if ptr != 0
    ]

    md = f"""# ZV-E10 `av-cam.bin` 色彩管道逆向映射表

> 由 [`tools/extract_zve10_color_map.py`](../tools/extract_zve10_color_map.py) 自动校验并生成，仅依据本机 `av-cam.bin` 静态反汇编与二进制实证。

## 1. 固件与内存隔离基准
- **参考固件文件**：`{bin_path.name}`
- **固件大小**：`{info["size"]}` bytes (`0x{info["size"]:08X}`)
- **加载基址 (`BASE`)**：`0x{FW_BASE:08X}`（映射末址 `0x{FW_BASE + info["size"]:08X}`）
- **GOT 基址**：`0x{GOT_BASE:08X}`
- **SHA-256**：`{info["sha256"]}`
- **自由 RAM 分配**（避开 `av-cam.bin` 本体与 `zvp_craw` 的 `0x6471AC00..0x6471FFFF`）：
  - `ZVP_COLOR_SHM_VMA`：`0x64720000 .. 0x64723FFF`（16 KiB 无锁 Ping-Pong SHM）
  - `ZVP_COLOR_CODE_VMA`：`0x64724000 .. 0x64727FFF`（16 KiB Thumb-2 LIRO Hook 代码段）

## 2. CC 管道可写 `.data` VTable 映射

两条路径均调用统一槽位函数原型 `void slot_fn(void *param1, void *param2)`，写入同一下游数据结构 `coord_out = *(uint8_t **)((uint8_t *)param2 + 0x64)`，返回后均由 `CC_Conv4 (0x63B1AD9C)` 与 `CC_MatrixExpand (0x63B1AA2C)` 打包进硬件驱动参数块。

### 2.1 VTable A — `CC_Cap` 静照显影（基址 `0x{VTABLE_A_VA:08X}`）
由 `0x63B2D39C` 经 `0x63B2D3CC: add r3, pc` 分派。跳过 `A[4]` @ `0x645F0874`（no-op `0x63DF0A05`）。

| 槽位 | `.data` VA | 原厂 Thumb 函数 | 对应 Thunk |
| :--- | :--- | :--- | :--- |
{rows_a}

### 2.2 VTable B — `CC_MonLV` 实时取景 / 录像（基址 `0x{VTABLE_B_VA:08X}`）
由 `0x63B2E70C` 经 `0x63B2E7EA: add r3, pc` 分派。{len(EXPECTED_VTABLE_B)} 个活跃槽位映射到 {len(EXPECTED_UNIQUE_LIVE_ORIG)} 个唯一原厂函数。

| 槽位 | `.data` VA | 原厂 Thumb 函数 | 对应 Thunk |
| :--- | :--- | :--- | :--- |
{rows_b}

### 2.3 `coord_out` 下游参数结构精确偏移
| 偏移 | 类型 | 字段含义 | 说明 |
| :--- | :--- | :--- | :--- |
| `+0x0C` | `uint8_t` | `lut_enable` | `1` 开启 3D LUT，`0` 关闭 |
| `+0x0D` | `uint8_t` | `lut_blend_y` | `0x20` (`32`) = 100% |
| `+0x0E` | `uint8_t` | `lut_blend_c` | `0x20` (`32`) = 100% |
| `+0x0F` | `uint8_t` | `lut_mode_flag` | 常规 `1`（经 `CC_Conv4` 取反后写 `r4+0xA7=0`） |
| `+0x10` | `uint8_t` | `lut_bypass_hi` | 常规 `0` |
| `+0x14` | `uint32_t` | `lut_table_ptr` | 指向 1620 字节预置换 `uint32_t[405]` 表 |
| `+0x18` | `uint8_t` | `lut_write_flag` | `1` 触发硬件 3D LUT DMA 写入 |
| `+0x36` | `int16_t[8]` | `coef8[8]` | 8-Coef 色彩系数（由 `CC_Conv4` 复制到 `r4+0x2E`） |
| `+0x50` | `int16_t[9]` | `mat3x3[9]` | 行主序 Q10 3×3 色彩矩阵（`1.0 = 1024`）；`aux` 镜像于 `*(*(param2+0x58))+0xAE` |

### 2.4 CC 3D LUT 硬件格式（`0x63AFEE10`）
- **网格尺度**：`5(Y) × 9(Cb) × 9(Cr) = 405`，线性索引 `idx = iy * 81 + icb * 9 + icr`。
- **Y 轴 (`0x63ED5828`)**：`{info["y_axis"]}`
- **Cb/Cr 轴 (`0x63ED5832`)**：`{info["c_axis"]}`
- **硬件置换表 (`0x63ED54FE`)**：`uint16_t[405]`，`0..404` 全排列，已内嵌至 `g_zvp_stock_lut3d_perm`。
- **32-bit 项位域**：`((dY & 0x7F) << 16) | ((dCb & 0x7F) << 8) | (dCr & 0x7F)`，三通道均为 7-bit 有符号补码（`[-64, +63]`）。

## 3. EC Gamma 管道（96 点 16-bit 分段样条）
- LiveView (`0x63BE0618`)、Still Capture (`0x63BE0898`)、Movie (`0x63BE0DEC`) 全量汇聚至 `EC_Knots (0x63BE0148)`，通过 `.data` 目录 **`0x{EC_DIR_VA:08X}`**（`36 × 2 = 72` 槽位，`gamma_id * 2 + sub_id`）索引静态曲线记录，共有 **{info["ec_non_null_cnt"]}** 个非空指针槽位。
- **记录格式 (`zvp_ec_gamma_rec_t`, 436 bytes = 109 × `uint32_t`)**：
  - `y[96]`：输出值 `0..65500`（硬件输出右移 6 位四舍五入至 `0..1023`）。
  - `exps[9]`：9 段指数，实证 `sum(1 << exps[i]) == 96`（Standard `sub=0` 为 `{info["sub0_rec"][96:105]}`，`sub=1` 为 `{info["sub1_rec"][96:105]}`）。
  - 尾部 4 字：`bit_depth = 12`, `flag0`, `flag1`, `flag2`。
- **段坐标表**：起始 `0x63EE1D02` = `{info["ec_seg_start"]}`，段宽 `0x63EE1D14` = `{info["ec_seg_width"]}`。
- **非空原厂目录槽位**：{", ".join(ec_non_null)}
"""
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(md, encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description="ZV-E10 av-cam.bin 色彩管道逆向校验与提取")
    parser.add_argument("--bin", type=Path, default=DEFAULT_BIN, help="av-cam.bin 路径")
    args = parser.parse_args()

    if not args.bin.is_file():
        print(f"错误: 找不到固件文件 {args.bin}", file=sys.stderr)
        return 1

    info = verify_and_extract(args.bin)
    hdr_path = REPO_ROOT / "include" / "zvp_color_stock_tables.h"
    doc_path = REPO_ROOT / "docs" / "zve10_color_pipeline_map.md"
    write_stock_header(info, hdr_path)
    write_pipeline_doc(info, args.bin, doc_path)
    print(
        f"OK sha256={info['sha256']} ec_non_null={info['ec_non_null_cnt']}/72 -> "
        f"{hdr_path} , {doc_path}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
