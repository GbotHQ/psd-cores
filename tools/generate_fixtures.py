#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Generate psd-core test fixtures.

Authoring-time only. Requires psd-tools (toolbox Python) and numpy. The
committed fixtures and tests/fixtures/manifest.json are the runtime input;
tests never invoke Python.

Run:
    /home/gambot/.local/share/toolbox/bin/python tools/generate_fixtures.py
"""

from __future__ import annotations

import hashlib
import json
import struct
from pathlib import Path

import numpy as np
from PIL import Image
from psd_tools import PSDImage
from psd_tools.api.layers import Group, PixelLayer
from psd_tools.constants import BlendMode, Compression, Tag
from psd_tools.psd.layer_and_mask import LayerInfo, LayerInfoBlock

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "tests" / "fixtures"


def write(name: str, data: bytes) -> None:
    (OUT / name).write_bytes(data)


def save(psd: PSDImage, name: str, version: int = 1) -> bytes:
    psd._record.header.version = version
    psd._updated = False
    path = OUT / name
    psd.save(path)
    return path.read_bytes()


def set_compression(psd: PSDImage, compression: Compression) -> None:
    psd._record.image_data.compression = compression


def set_composite(psd: PSDImage, planes: list[bytes]) -> None:
    psd._record.image_data.set_data(planes, psd._record.header)


def flat_color_planes(header, values: tuple[int, ...]) -> list[bytes]:
    """Build planar composite bytes for RGB or grayscale at the document depth."""
    count = header.channels
    pixels = header.width * header.height
    planes = []
    for channel in range(count):
        value = values[min(channel, len(values) - 1)]
        if header.depth == 8:
            planes.append(bytes([value & 0xFF]) * pixels)
        elif header.depth == 16:
            planes.append(struct.pack(">H", value & 0xFFFF) * pixels)
        elif header.depth == 32:
            planes.append(struct.pack(">f", float(value)) * pixels)
        else:
            raise ValueError(header.depth)
    return planes


def add_id(layer, layer_id: int) -> None:
    layer.tagged_blocks.set_data(Tag.LAYER_ID, layer_id)


def add_unknown_tag(layer, key: bytes, data: bytes) -> None:
    from psd_tools.psd.tagged_blocks import TaggedBlock

    layer.tagged_blocks[key] = TaggedBlock(key=key, data=data)


def rich_layers(psd: PSDImage, depth: int = 8) -> None:
    """Nested groups, IDs, names, blend/opacity/clipping, a mask, odd tag."""
    dtype = np.uint16 if depth == 16 else np.uint8
    full = max_value(depth)
    outer = Group.new(psd, name="Outer")
    psd.append(outer)
    add_id(outer, 101)
    outer.opacity = 180
    outer.blend_mode = BlendMode.MULTIPLY
    outer.name = "Outer"

    inner = Group.new(outer, name="Inner")
    outer.append(inner)
    add_id(inner, 102)
    inner.opacity = 90
    inner.blend_mode = BlendMode.SCREEN
    inner.name = "Inner"

    arr_a = np.zeros((2, 3, 3), dtype=dtype)
    arr_a[..., 0] = full
    arr_a[..., 1] = full // 2
    arr_a[..., 2] = full // 4
    if depth == 8:
        arr_a[0, 0] = [10, 20, 30]
        arr_a[1, 2] = [200, 100, 50]
    else:
        arr_a[0, 0] = [1000, 2000, 3000]
        arr_a[1, 2] = [60000, 40000, 20000]
    layer_a = PixelLayer.fromarray(
        arr_a, inner, name="Layer", top=2, left=3, compression=Compression.RLE
    )
    layer_a.name = "Léger"
    add_id(layer_a, 103)
    layer_a.opacity = 200
    layer_a.fill_opacity = 128
    layer_a.clipping = True
    layer_a.visible = False
    layer_a.blend_mode = BlendMode.MULTIPLY
    layer_a.create_mask(Image.new("L", (3, 2), 128), top=1, left=1)
    layer_a.mask.flags.pos_relative_to_layer = True
    layer_a.mask.flags.mask_disabled = True
    layer_a.mask.flags.invert_mask = True
    add_unknown_tag(layer_a, b"zzzz", b"odd")
    add_unknown_tag(layer_a, b"zzzy", b"ab")

    arr_b = np.zeros((7, 9, 3), dtype=dtype)
    for y in range(7):
        for x in range(9):
            arr_b[y, x] = [
                (x * 17 + y * 3) % (full + 1),
                (x * 5 + y * 23) % (full + 1),
                (x * 11 + y * 7) % (full + 1),
            ]
    layer_b = PixelLayer.fromarray(
        arr_b, psd, name="B", compression=Compression.RLE
    )
    add_id(layer_b, 104)
    layer_b.name = "日本語"
    return


def max_value(depth: int) -> int:
    return 65535 if depth == 16 else 255


def make_rgb8_rle() -> None:
    psd = PSDImage.new("RGB", (9, 7), compression=Compression.RLE)
    rich_layers(psd, 8)
    set_compression(psd, Compression.RLE)
    set_composite(psd, flat_color_planes(psd._record.header, (12, 34, 56)))
    save(psd, "rgb8_rle.psd")


def make_rgb8_raw() -> None:
    psd = PSDImage.new("RGB", (7, 5), compression=Compression.RAW)
    arr = np.zeros((5, 7, 3), dtype=np.uint8)
    for y in range(5):
        for x in range(7):
            arr[y, x] = [x * 10 + 1, y * 20 + 2, x * y + 3]
    layer = PixelLayer.fromarray(
        arr, psd, name="Raw", compression=Compression.RAW
    )
    add_id(layer, 201)
    set_compression(psd, Compression.RAW)
    set_composite(psd, flat_color_planes(psd._record.header, (0, 0, 0)))
    save(psd, "rgb8_raw.psd")


def make_gray8_rle() -> None:
    psd = PSDImage.new("L", (5, 4), compression=Compression.RLE)
    arr = np.arange(20, dtype=np.uint8).reshape(4, 5) * 10
    layer = PixelLayer.fromarray(
        arr, psd, name="Gray", compression=Compression.RLE
    )
    add_id(layer, 301)
    layer.create_mask(Image.new("L", (2, 2), 200), top=1, left=1)
    layer.mask.flags.invert_mask = True
    set_compression(psd, Compression.RLE)
    set_composite(psd, flat_color_planes(psd._record.header, (77,)))
    save(psd, "gray8_rle.psd")


def make_rgb16_rle() -> None:
    psd = PSDImage.new("RGB", (5, 4), depth=16, compression=Compression.RLE)
    arr = np.zeros((4, 5, 3), dtype=np.uint16)
    for y in range(4):
        for x in range(5):
            arr[y, x] = [1000 + x * 100, 20000 + y * 1000, 40000 + x + y]
    layer = PixelLayer.fromarray(
        arr, psd, name="Deep", compression=Compression.RLE
    )
    add_id(layer, 401)
    set_compression(psd, Compression.RLE)
    set_composite(psd, flat_color_planes(psd._record.header, (1000, 2000, 3000)))
    save(psd, "rgb16_rle.psd")


def make_gray16_raw_psb() -> None:
    psd = PSDImage.new("L", (4, 3), depth=16, compression=Compression.RAW)
    psd._record.header.version = 2
    arr = np.zeros((3, 4), dtype=np.uint16)
    for y in range(3):
        for x in range(4):
            arr[y, x] = 1000 * (y + 1) + x
    layer = PixelLayer.fromarray(
        arr, psd, name="PSB Gray", compression=Compression.RAW
    )
    add_id(layer, 501)
    set_compression(psd, Compression.RAW)
    set_composite(psd, flat_color_planes(psd._record.header, (0xBEEF,)))
    save(psd, "gray16_raw.psb", version=2)


def make_rgb8_rle_psb() -> None:
    psd = PSDImage.new("RGB", (6, 4), compression=Compression.RLE)
    psd._record.header.version = 2
    rich_layers(psd, 8)
    set_compression(psd, Compression.RLE)
    set_composite(psd, flat_color_planes(psd._record.header, (9, 8, 7)))
    save(psd, "rgb8_rle.psb", version=2)


def make_rgb32_raw() -> None:
    psd = PSDImage.new("RGB", (3, 2), depth=32, compression=Compression.RAW)
    arr = np.zeros((2, 3, 3), dtype=np.float32)
    arr[0, 0] = [0.25, 0.5, 0.75]
    arr[1, 2] = [1.0, 0.0, 0.5]
    layer = PixelLayer.fromarray(
        arr, psd, name="Float", compression=Compression.RAW
    )
    add_id(layer, 601)
    set_compression(psd, Compression.RAW)
    set_composite(psd, flat_color_planes(psd._record.header, (0.5, 0.25, 0.125)))
    save(psd, "rgb32_raw.psd")


def make_lr16() -> None:
    source = OUT / "rgb16_rle.psd"
    psd = PSDImage.open(source)
    info = psd._record.layer_and_mask_information.layer_info
    assert info is not None and info.layer_records
    from psd_tools.psd.tagged_blocks import TaggedBlock

    block = LayerInfoBlock(
        layer_count=info.layer_count,
        layer_records=info.layer_records,
        channel_image_data=info.channel_image_data,
    )
    psd._record.layer_and_mask_information.tagged_blocks[Tag.LAYER_16.value] = (
        TaggedBlock(key=Tag.LAYER_16.value, data=block)
    )
    psd._record.layer_and_mask_information.layer_info = LayerInfo()
    psd._updated = False
    psd.save(OUT / "rgb16_lr16.psd")


def make_resources() -> None:
    psd = PSDImage.new("RGB", (4, 3), compression=Compression.RLE)
    arr = np.zeros((3, 4, 3), dtype=np.uint8)
    arr[..., 0] = 255
    layer = PixelLayer.fromarray(arr, psd, name="Res", compression=Compression.RLE)
    add_id(layer, 701)
    add_unknown_tag(layer, b"qrst", b"x")
    psd._record.image_resources[1005] = _resource(
        1005, struct.pack(">IHHIHH", 300 << 16, 1, 1, 300 << 16, 1, 1)
    )
    psd._record.image_resources[1039] = _resource(
        1039, b"ICC!" + bytes(range(0, 124))
    )
    psd._record.image_resources[0x7F00] = _resource(
        0x7F00, b"PSD-CORE-UNKNOWN-ODD!"
    )
    set_compression(psd, Compression.RLE)
    set_composite(psd, flat_color_planes(psd._record.header, (1, 2, 3)))
    save(psd, "resources.psd")


def _resource(key: int, data: bytes):
    from psd_tools.psd.image_resources import ImageResource

    return ImageResource(key=key, data=data)


def make_rgba8_rle() -> None:
    psd = PSDImage.new("RGBA", (5, 3), compression=Compression.RLE)
    arr = np.zeros((3, 5, 4), dtype=np.uint8)
    for y in range(3):
        for x in range(5):
            arr[y, x] = [10 + x, 20 + y, 30 + x + y, 200 - x]
    layer = PixelLayer.fromarray(
        arr, psd, name="Alpha", compression=Compression.RLE
    )
    add_id(layer, 901)
    set_compression(psd, Compression.RLE)
    set_composite(psd, flat_color_planes(psd._record.header, (10, 20, 30, 200)))
    save(psd, "rgba8_rle.psd")


def make_rgb32_rle() -> None:
    psd = PSDImage.new("RGB", (3, 2), depth=32, compression=Compression.RLE)
    arr = np.zeros((2, 3, 3), dtype=np.float32)
    arr[0, 1] = [0.125, 0.375, 0.625]
    arr[1, 0] = [0.875, 0.75, 0.5]
    layer = PixelLayer.fromarray(
        arr, psd, name="Float RLE", compression=Compression.RLE
    )
    add_id(layer, 902)
    set_compression(psd, Compression.RLE)
    set_composite(psd, flat_color_planes(psd._record.header, (0.25, 0.5, 0.75)))
    save(psd, "rgb32_rle.psd")


def make_zip_layer() -> None:
    psd = PSDImage.new("RGB", (4, 3), compression=Compression.RAW)
    arr = np.zeros((3, 4, 3), dtype=np.uint8)
    arr[..., 0] = 40
    zipped = PixelLayer.fromarray(
        arr, psd, name="Zip", compression=Compression.ZIP
    )
    add_id(zipped, 801)
    predicted = PixelLayer.fromarray(
        arr, psd, name="ZipPred", compression=Compression.ZIP_WITH_PREDICTION
    )
    add_id(predicted, 802)
    set_compression(psd, Compression.RAW)
    set_composite(psd, flat_color_planes(psd._record.header, (0, 0, 0)))
    save(psd, "zip_layer.psd")


def make_zip_composite() -> None:
    image = Image.new("RGB", (4, 3), (11, 22, 33))
    psd = PSDImage.frompil(image, compression=Compression.ZIP)
    psd._updated = False
    psd.save(OUT / "zip_composite.psd")


def make_1x1() -> None:
    psd = PSDImage.new("L", (1, 1), compression=Compression.RAW)
    set_composite(psd, [b"\x7f"])
    save(psd, "gray8_1x1.psd")


def patch(base: bytes, edits: list[tuple[int, bytes]]) -> bytes:
    data = bytearray(base)
    for offset, replacement in edits:
        data[offset : offset + len(replacement)] = replacement
    return bytes(data)


def make_malformed() -> None:
    base = (OUT / "rgb8_rle.psd").read_bytes()
    write("truncated_header.psd", base[:13])
    write("truncated_layers.psd", base[: len(base) * 6 // 10])
    write("truncated_composite.psd", base[:-7])
    write("bad_signature.psd", patch(base, [(0, b"8BPX")]))
    write("bad_version.psd", patch(base, [(4, b"\x00\x03")]))
    write("zero_size.psd", patch(base, [(14, b"\x00\x00\x00\x00"), (18, b"\x00\x00\x00\x00")]))
    write("bad_depth.psd", patch(base, [(22, b"\x00\x07")]))
    write("cmyk.psd", patch(base, [(12, b"\x00\x04"), (24, b"\x00\x04")]))
    write("bad_resource_length.psd", patch(base, [(30, b"\x7f\xff\xff\xff")]))

    tiny = (OUT / "gray8_1x1.psd").read_bytes()
    huge = patch(tiny, [(14, (30000).to_bytes(4, "big")), (18, (30000).to_bytes(4, "big"))])
    write("huge_dims.psd", huge)

    rle_psd = PSDImage.open(OUT / "gray8_rle.psd")
    image_data = rle_psd._record.image_data.data
    raw = (OUT / "gray8_rle.psd").read_bytes()
    start = len(raw) - len(image_data)
    bad = bytearray(raw)
    # First row of the merged RLE table: claim a huge compressed row.
    bad[start : start + 2] = b"\xff\xff"
    write("bad_rle.psd", bytes(bad))


def make_manifest() -> None:
    entries = []
    for path in sorted(OUT.glob("*")):
        if path.name == "manifest.json" or not path.is_file():
            continue
        data = path.read_bytes()
        entries.append(
            {
                "file": path.name,
                "bytes": len(data),
                "sha256": hashlib.sha256(data).hexdigest(),
            }
        )
    manifest = {
        "generator": "tools/generate_fixtures.py",
        "psd_tools": __import__("psd_tools").__version__,
        "files": entries,
    }
    (OUT / "manifest.json").write_text(
        json.dumps(manifest, indent=2, sort_keys=True) + "\n"
    )


def main() -> None:
    OUT.mkdir(parents=True, exist_ok=True)
    for path in OUT.iterdir():
        if path.is_file():
            path.unlink()
    make_rgb8_rle()
    make_rgb8_raw()
    make_gray8_rle()
    make_rgb16_rle()
    make_gray16_raw_psb()
    make_rgb8_rle_psb()
    make_rgb32_raw()
    make_rgb32_rle()
    make_rgba8_rle()
    make_lr16()
    make_resources()
    make_zip_layer()
    make_zip_composite()
    make_1x1()
    make_malformed()
    make_manifest()
    for path in sorted(OUT.glob("*")):
        print(f"{path.name:28s} {path.stat().st_size:8d}")


if __name__ == "__main__":
    main()
