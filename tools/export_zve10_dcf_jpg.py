#!/usr/bin/env python3
"""
将 1920x1080 标定靶图导出为兼容 Sony ZV-E10 相机回放的 DCF / EXIF JPEG。

关键兼容性要求（Sony BIONZ X / ZV-E10 硬件解码与相册回放规范）：
  1. JPEG 编码必须为 Baseline DCT (SOF0) + YUV 4:2:2 (subsampling=1)，不可用 Progressive 或 4:4:4。
  2. 原生分辨率适配：默认采用 3x 最近邻零模糊放大 (5760x3240) 居中贴入 ZV-E10 原生
     16:9 L 档画布 (6000x3376, RGB(32,32,32) 底)，彻底保留色块精确像素值且宽高整除 16。
  3. 完整 Sony ZV-E10 APP1 EXIF (Exif 0232 / Make="SONY" / Model="ZV-E10" / YCbCrPositioning=2 /
     R98 Interop) 与 160x120 (4:3 居中 16:9 内容) IFD1 缩略图。
  4. 可选 --template-jpg 传入任意一张 ZV-E10 实拍原图，自动克隆完整 Sony MakerNote
     并替换为当前像素与缩略图，以应对个别固件对 MakerNote 字段的严格校验。
"""

from __future__ import annotations

import argparse
from datetime import datetime
import io
from pathlib import Path

import piexif
from PIL import Image

DEFAULT_INPUT = Path(__file__).resolve().parent / "calibration_target_1920x1080.png"
DEFAULT_OUTPUT = Path(__file__).resolve().parent / "DSC09999.JPG"

TARGET_PROFILES = {
    "6000x3376": (6000, 3376, 3),   # ZV-E10 16:9 L (20M) 原生尺寸：3x 最近邻 + 小边距
    "4240x2400": (4240, 2400, 2),   # ZV-E10 16:9 M (10M) 原生尺寸：2x 最近邻 + 边距
    "3008x1688": (3008, 1688, 1),   # ZV-E10 16:9 S (5.1M) 原生尺寸
    "3840x2160": (3840, 2160, 2),   # 4K 16:9 整数 2x
}
BG_RGB = (32, 32, 32)


def compose_canvas(src: Image.Image, out_w: int, out_h: int, int_scale: int) -> Image.Image:
    src_rgb = src.convert("RGB")
    sw, sh = src_rgb.size
    if sw * int_scale <= out_w and sh * int_scale <= out_h and int_scale >= 1:
        resized = src_rgb.resize((sw * int_scale, sh * int_scale), Image.Resampling.NEAREST)
        canvas = Image.new("RGB", (out_w, out_h), BG_RGB)
        ox = (out_w - resized.width) // 2
        oy = (out_h - resized.height) // 2
        canvas.paste(resized, (ox, oy))
        return canvas
    return src_rgb.resize((out_w, out_h), Image.Resampling.LANCZOS)


def make_thumbnail_160x120(img: Image.Image) -> bytes:
    """生成符合 DCF/Sony 标准的 160x120 4:3 Baseline YUV4:2:2 缩略图（16:9 内容上下留灰边）。"""
    thumb_canvas = Image.new("RGB", (160, 120), (0, 0, 0))
    scaled_h = max(1, int(round(160 * img.height / img.width)))
    scaled = img.resize((160, scaled_h), Image.Resampling.BILINEAR)
    y0 = max(0, (120 - scaled_h) // 2)
    thumb_canvas.paste(scaled.crop((0, 0, 160, min(120, scaled_h))), (0, y0))
    buf = io.BytesIO()
    thumb_canvas.save(
        buf,
        format="JPEG",
        quality=85,
        subsampling=1,  # YUV 4:2:2
        progressive=False,
        optimize=False,
    )
    return buf.getvalue()


def build_sony_exif_bytes(
    width: int,
    height: int,
    thumb_bytes: bytes,
    template_jpg: Path | None,
) -> bytes:
    now_str = datetime.now().strftime("%Y:%m:%d %H:%M:%S").encode("ascii")

    if template_jpg is not None:
        raw_tpl = piexif.load(str(template_jpg))
        exif_dict = {
            "0th": dict(raw_tpl.get("0th", {})),
            "Exif": dict(raw_tpl.get("Exif", {})),
            "GPS": {},
            "Interop": dict(raw_tpl.get("Interop", {})),
            "1st": dict(raw_tpl.get("1st", {})),
            "thumbnail": thumb_bytes,
        }
        # 确保与生成图实际尺寸和方向严格一致
        exif_dict["0th"][piexif.ImageIFD.Orientation] = 1
        exif_dict["0th"][piexif.ImageIFD.ImageWidth] = width
        exif_dict["0th"][piexif.ImageIFD.ImageLength] = height
        exif_dict["Exif"][piexif.ExifIFD.PixelXDimension] = width
        exif_dict["Exif"][piexif.ExifIFD.PixelYDimension] = height
        exif_dict["Exif"][piexif.ExifIFD.ColorSpace] = 1
        exif_dict["0th"].pop(piexif.ImageIFD.JPEGInterchangeFormat, None)
        exif_dict["0th"].pop(piexif.ImageIFD.JPEGInterchangeFormatLength, None)
        exif_dict["1st"][piexif.ImageIFD.Compression] = 6
        exif_dict["1st"][piexif.ImageIFD.XResolution] = (72, 1)
        exif_dict["1st"][piexif.ImageIFD.YResolution] = (72, 1)
        exif_dict["1st"][piexif.ImageIFD.ResolutionUnit] = 2
        exif_dict["1st"][piexif.ImageIFD.YCbCrPositioning] = 2
        return piexif.dump(exif_dict)

    zeroth_ifd = {
        piexif.ImageIFD.ImageDescription: b"                               ",
        piexif.ImageIFD.Make: b"SONY",
        piexif.ImageIFD.Model: b"ZV-E10",
        piexif.ImageIFD.Orientation: 1,
        piexif.ImageIFD.XResolution: (350, 1),
        piexif.ImageIFD.YResolution: (350, 1),
        piexif.ImageIFD.ResolutionUnit: 2,
        piexif.ImageIFD.Software: b"ZV-E10 v2.03",
        piexif.ImageIFD.DateTime: now_str,
        piexif.ImageIFD.YCbCrPositioning: 2,
    }

    exif_ifd = {
        piexif.ExifIFD.ExposureTime: (1, 60),
        piexif.ExifIFD.FNumber: (40, 10),
        piexif.ExifIFD.ExposureProgram: 3,
        piexif.ExifIFD.ISOSpeedRatings: 100,
        piexif.ExifIFD.ExifVersion: b"0232",
        piexif.ExifIFD.DateTimeOriginal: now_str,
        piexif.ExifIFD.DateTimeDigitized: now_str,
        piexif.ExifIFD.ComponentsConfiguration: b"\x01\x02\x03\x00",
        piexif.ExifIFD.CompressedBitsPerPixel: (3, 1),
        piexif.ExifIFD.BrightnessValue: (500, 100),
        piexif.ExifIFD.ExposureBiasValue: (0, 10),
        piexif.ExifIFD.MaxApertureValue: (300, 100),
        piexif.ExifIFD.MeteringMode: 5,
        piexif.ExifIFD.LightSource: 0,
        piexif.ExifIFD.Flash: 16,
        piexif.ExifIFD.FocalLength: (350, 10),
        piexif.ExifIFD.FlashpixVersion: b"0100",
        piexif.ExifIFD.ColorSpace: 1,
        piexif.ExifIFD.PixelXDimension: width,
        piexif.ExifIFD.PixelYDimension: height,
        piexif.ExifIFD.FileSource: b"\x03",
        piexif.ExifIFD.SceneType: b"\x01",
        piexif.ExifIFD.CustomRendered: 0,
        piexif.ExifIFD.ExposureMode: 0,
        piexif.ExifIFD.WhiteBalance: 0,
        piexif.ExifIFD.DigitalZoomRatio: (1, 1),
        piexif.ExifIFD.FocalLengthIn35mmFilm: 52,
        piexif.ExifIFD.SceneCaptureType: 0,
        piexif.ExifIFD.Contrast: 0,
        piexif.ExifIFD.Saturation: 0,
        piexif.ExifIFD.Sharpness: 0,
    }

    interop_ifd = {
        piexif.InteropIFD.InteroperabilityIndex: b"R98",
    }

    first_ifd = {
        piexif.ImageIFD.Compression: 6,
        piexif.ImageIFD.XResolution: (72, 1),
        piexif.ImageIFD.YResolution: (72, 1),
        piexif.ImageIFD.ResolutionUnit: 2,
        piexif.ImageIFD.YCbCrPositioning: 2,
    }

    exif_dict = {
        "0th": zeroth_ifd,
        "Exif": exif_ifd,
        "GPS": {},
        "Interop": interop_ifd,
        "1st": first_ifd,
        "thumbnail": thumb_bytes,
    }
    return piexif.dump(exif_dict)


def inspect_jpeg_markers(data: bytes) -> dict:
    assert data[:2] == b"\xff\xd8", "缺少 JPEG SOI"
    pos = 2
    markers: list[str] = []
    sof0_info = None
    while pos + 2 <= len(data):
        if data[pos] != 0xFF:
            break
        marker = data[pos : pos + 2]
        pos += 2
        if marker == b"\xff\xda":  # SOS
            markers.append("SOS")
            break
        if marker == b"\xff\xd9":  # EOI
            markers.append("EOI")
            break
        if pos + 2 > len(data):
            break
        seg_len = int.from_bytes(data[pos : pos + 2], "big")
        payload = data[pos + 2 : pos + seg_len]
        if marker == b"\xff\xe1":
            markers.append(f"APP1({payload[:4].decode('ascii', 'replace')})")
        elif marker == b"\xff\xc0":
            h = int.from_bytes(payload[1:3], "big")
            w = int.from_bytes(payload[3:5], "big")
            comps = [
                (payload[6 + i * 3], payload[7 + i * 3] >> 4, payload[7 + i * 3] & 0xF)
                for i in range(payload[5])
            ]
            sof0_info = {"w": w, "h": h, "components": comps}
            markers.append("SOF0")
        elif marker == b"\xff\xc2":
            markers.append("SOF2(PROGRESSIVE!)")
        else:
            markers.append(f"0x{marker[1]:02X}")
        pos += seg_len
    return {"markers": markers, "sof0": sof0_info}


def strip_leading_app0(jpeg_bytes: bytes) -> bytes:
    """确保 SOI (FFD8) 后紧跟 APP1 (FFE1 Exif)，剥离 Pillow 插入的 JFIF APP0 (FFE0)。"""
    if len(jpeg_bytes) < 6 or jpeg_bytes[:2] != b"\xff\xd8":
        return jpeg_bytes
    pos = 2
    out = bytearray(jpeg_bytes[:2])
    while pos + 4 <= len(jpeg_bytes) and jpeg_bytes[pos] == 0xFF:
        marker = jpeg_bytes[pos : pos + 2]
        if marker in (b"\xff\xda", b"\xff\xd9"):
            out.extend(jpeg_bytes[pos:])
            return bytes(out)
        seg_len = int.from_bytes(jpeg_bytes[pos + 2 : pos + 4], "big")
        seg_end = pos + 2 + seg_len
        if marker != b"\xff\xe0":
            out.extend(jpeg_bytes[pos:seg_end])
        pos = seg_end
    out.extend(jpeg_bytes[pos:])
    return bytes(out)


def main() -> int:
    parser = argparse.ArgumentParser(description="导出兼容 Sony ZV-E10 回放的 DCF JPEG")
    parser.add_argument("--input", type=Path, default=DEFAULT_INPUT, help="输入 PNG/图像路径")
    parser.add_argument("--out", type=Path, default=DEFAULT_OUTPUT, help="输出 DCF JPG 路径")
    parser.add_argument(
        "--profile",
        choices=sorted(TARGET_PROFILES.keys()),
        default="6000x3376",
        help="输出画布规格（默认 ZV-E10 原生 16:9 L 档 6000x3376）",
    )
    parser.add_argument("--quality", type=int, default=98, help="JPEG 质量 (1..100，默认 98)")
    parser.add_argument("--template-jpg", type=Path, default=None, help="可选：传入一张 ZV-E10 实拍原图以克隆其完整 Sony MakerNote")
    args = parser.parse_args()

    out_w, out_h, int_scale = TARGET_PROFILES[args.profile]
    src = Image.open(args.input)
    canvas = compose_canvas(src, out_w, out_h, int_scale)
    thumb_bytes = make_thumbnail_160x120(canvas)
    exif_bytes = build_sony_exif_bytes(out_w, out_h, thumb_bytes, args.template_jpg)

    buf = io.BytesIO()
    canvas.save(
        buf,
        format="JPEG",
        quality=args.quality,
        subsampling=1,      # YUV 4:2:2 (Sony 硬件解码标准)
        progressive=False,  # 必须 Baseline DCT
        optimize=False,
        exif=exif_bytes,
    )
    clean_jpg = strip_leading_app0(buf.getvalue())

    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(clean_jpg)

    info = inspect_jpeg_markers(clean_jpg)
    print(f"OK generated {args.out} ({args.out.stat().st_size} bytes)")
    print(f"   markers={info['markers']}")
    print(f"   sof0={info['sof0']}, thumb={len(thumb_bytes)}B")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
