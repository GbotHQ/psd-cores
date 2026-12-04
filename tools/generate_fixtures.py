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
import zlib
from pathlib import Path

import numpy as np
from PIL import Image
from psd_tools import PSDImage
from psd_tools.api.layers import Group, PixelLayer
from psd_tools.compression import decode_prediction, encode_prediction
from psd_tools.constants import BlendMode, ColorMode, Compression, Tag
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



# --- Additional color modes, depths, and compression ----------------------
#
# The fixtures in this section are written byte-for-byte by this script rather
# than through psd-tools' writer, because psd-tools cannot express every mode
# and depth combination (a multichannel document with three color planes, a
# bitmap layer, a 16-bit CMYK document). Every file is then opened with
# psd-tools and every stored plane is compared with the source array before its
# ground-truth hash is recorded, so the C++ tests compare against psd-tools'
# independent decoder and against the arrays that were written.

MODE_SOURCES: list[dict] = []
AE_CORPUS: list[dict] = []


def be16(value: int) -> bytes:
    return struct.pack(">H", value & 0xFFFF)


def be32(value: int) -> bytes:
    return struct.pack(">I", value & 0xFFFFFFFF)


def si32(value: int) -> bytes:
    return struct.pack(">i", value)


def packbits_row(row: bytes) -> bytes:
    """Apple PackBits, the RLE row encoding PSD uses."""
    out = bytearray()
    position = 0
    while position < len(row):
        run = 1
        while (
            position + run < len(row)
            and run < 128
            and row[position + run] == row[position]
        ):
            run += 1
        if run >= 3:
            out.append((1 - run) & 0xFF)
            out.append(row[position])
            position += run
            continue
        start = position
        literal = 0
        while position < len(row) and literal < 128:
            next_run = 1
            while (
                position + next_run < len(row)
                and next_run < 128
                and row[position + next_run] == row[position]
            ):
                next_run += 1
            if next_run >= 3:
                break
            position += 1
            literal += 1
        out.append(literal - 1)
        out.extend(row[start : start + literal])
    return bytes(out)


def row_bytes_for(width: int, depth: int) -> int:
    if depth == 1:
        return (width + 7) // 8
    return width * depth // 8


def plane_bytes_for(plane, width: int, height: int, depth: int) -> bytes:
    """Stored row-major bytes for one plane of a source array."""
    if depth == 1:
        out = bytearray(row_bytes_for(width, 1) * height)
        for y in range(height):
            for x in range(width):
                if int(plane[y][x]):
                    out[y * row_bytes_for(width, 1) + x // 8] |= 0x80 >> (x % 8)
        return bytes(out)
    if depth == 8:
        return np.asarray(plane).astype(np.uint8).tobytes()
    if depth == 16:
        return np.asarray(plane).astype(">u2").tobytes()
    return np.asarray(plane).astype(">f4").tobytes()


def expanded_samples(stored: bytes, width: int, height: int, depth: int) -> bytes:
    """The bytes psd-core exposes: 1-bit rows expanded to one 0/1 byte each."""
    if depth != 1:
        return stored
    row = row_bytes_for(width, 1)
    out = bytearray(width * height)
    for y in range(height):
        for x in range(width):
            out[y * width + x] = (stored[y * row + x // 8] >> (7 - x % 8)) & 1
    return bytes(out)


def pack_rows(data: bytes, width: int, height: int, depth: int) -> list[bytes]:
    size = row_bytes_for(width, depth)
    return [data[y * size : (y + 1) * size] for y in range(height)]


def compress_planes(
    planes: list[bytes],
    width: int,
    height: int,
    depth: int,
    compression: Compression,
    version: int,
    prediction: bool = False,
) -> bytes:
    """Payload after the 2-byte compression field for a layer or the merged data."""
    joined = b"".join(planes)
    if compression == Compression.RAW:
        return joined
    if compression == Compression.RLE:
        rows = []
        for plane in planes:
            rows.extend(pack_rows(plane, width, height, depth))
        entries = b"".join(
            struct.pack(">I" if version == 2 else ">H", len(packbits_row(row)))
            for row in rows
        )
        return entries + b"".join(packbits_row(row) for row in rows)
    encoded = joined
    if prediction:
        encoded = encode_prediction(joined, width, height * len(planes), depth)
    return zlib.compress(encoded)


def channel_payload(
    plane: bytes,
    width: int,
    height: int,
    depth: int,
    compression: Compression,
    version: int,
) -> bytes:
    prediction = compression == Compression.ZIP_WITH_PREDICTION
    return be16(compression) + compress_planes(
        [plane], width, height, depth, compression, version, prediction
    )


def luni(name: str) -> bytes:
    encoded = name.encode("utf-16-be")
    return be32(len(encoded) // 2) + encoded


def layer_record_bytes(
    rect: tuple[int, int, int, int],
    channels: list[tuple[int, bytes]],
    name: str,
    blend: bytes = b"norm",
    opacity: int = 255,
    clipping: int = 0,
    flags: int = 0,
    mask: dict | None = None,
    tags: list[tuple[bytes, bytes]] | None = None,
    version: int = 1,
) -> bytes:
    top, left, bottom, right = rect
    out = bytearray()
    out += si32(top) + si32(left) + si32(bottom) + si32(right)
    out += be16(len(channels))
    for channel_id, payload in channels:
        out += struct.pack(">h", channel_id)
        out += struct.pack(">Q" if version == 2 else ">I", len(payload))
    out += b"8BIM" + blend
    out += bytes([opacity, clipping, flags, 0])
    extra = bytearray()
    if mask is None:
        extra += be32(0)
    else:
        mask_block = bytearray()
        mask_block += si32(mask["top"]) + si32(mask["left"])
        mask_block += si32(mask["bottom"]) + si32(mask["right"])
        mask_block += bytes([mask.get("default", 0), mask.get("flags", 0)])
        if mask.get("real"):
            mask_block += bytes(
                [mask.get("real_flags", 0), mask.get("real_default", 0)]
            )
            mask_block += si32(mask["real_top"]) + si32(mask["real_left"])
            mask_block += si32(mask["real_bottom"]) + si32(mask["real_right"])
        extra += be32(len(mask_block)) + mask_block
    extra += be32(0)  # blending ranges
    raw_name = name.encode("macroman")
    extra.append(len(raw_name))
    extra += raw_name
    extra += b"\x00" * ((4 - (1 + len(raw_name)) % 4) % 4)
    for key, data in tags or []:
        extra += b"8BIM" + key + be32(len(data)) + data
        if len(data) % 2:
            extra += b"\x00"
    if len(extra) % 2:
        extra.append(0)
    out += be32(len(extra)) + extra
    return bytes(out)


def build_psd(
    name: str,
    width: int,
    height: int,
    depth: int,
    color_mode: ColorMode,
    channels: int,
    color_mode_data: bytes,
    layers: list[tuple[bytes, list[bytes]]],
    composite_planes: list[bytes],
    compression: Compression,
    version: int = 1,
) -> None:
    """Write a complete PSD/PSB whose layer records are already serialized."""
    if version == 2:
        header = b"8BPS" + be16(2) + b"\x00" * 6
        header += be16(channels) + be32(height) + be32(width)
        header += be16(depth) + be16(int(color_mode))
        data = bytearray(header)
        data += be32(len(color_mode_data)) + color_mode_data
        data += be32(0)  # image resources
        layer_info = bytearray()
        layer_info += struct.pack(">h", len(layers))
        for record, _ in layers:
            layer_info += record
        for _, payloads in layers:
            for payload in payloads:
                layer_info += payload
        if len(layer_info) % 4:
            layer_info += b"\x00" * (4 - len(layer_info) % 4)
        body = bytearray()
        body += struct.pack(">Q", len(layer_info)) + layer_info
        body += be32(0)  # global layer mask info
        data += struct.pack(">Q", len(body)) + body
    else:
        header = b"8BPS" + be16(1) + b"\x00" * 6
        header += be16(channels) + be32(height) + be32(width)
        header += be16(depth) + be16(int(color_mode))
        data = bytearray(header)
        data += be32(len(color_mode_data)) + color_mode_data
        data += be32(0)  # image resources
        layer_info = bytearray()
        if layers:
            layer_info += struct.pack(">h", len(layers))
            for record, _ in layers:
                layer_info += record
            for _, payloads in layers:
                for payload in payloads:
                    layer_info += payload
            if len(layer_info) % 4:
                layer_info += b"\x00" * (4 - len(layer_info) % 4)
        body = bytearray()
        if layers:
            body += be32(len(layer_info)) + layer_info
        else:
            body += be32(0)
        body += be32(0)  # global layer mask info
        data += be32(len(body)) + body
    data += be16(compression)
    data += compress_planes(
        composite_planes,
        width,
        height,
        depth,
        compression,
        version,
        compression == Compression.ZIP_WITH_PREDICTION,
    )
    write(name, bytes(data))


def verify_layer_channels(
    layer, file: str, depth: int, expected: dict[int, tuple[bytes, int, int]]
) -> None:
    """Compare psd-tools' per-channel decode with the source planes."""
    for info, data in zip(layer._record.channel_info, layer._channels):
        channel_id = int(info.id)
        if channel_id not in expected:
            continue
        plane, width, height = expected[channel_id]
        stored = plane_bytes_for(plane, width, height, depth)
        if len(data.data) == 0:
            assert stored == b"", f"{file}: channel {channel_id} unexpectedly empty"
            continue
        decoded = data.get_data(width, height, depth, 1)
        assert decoded == stored, f"{file}: {layer.name} channel {channel_id}"
        MODE_SOURCES.append(
            {
                "owner": "layer",
                "file": file,
                "layer": layer.name,
                "channel": channel_id,
                "width": width,
                "height": height,
                "depth": depth,
                "fnv1a64": fnv1a64(expanded_samples(stored, width, height, depth)),
            }
        )


def write_mode_sources() -> None:
    lines = [
        "# psd-core color-mode fixture sources -- generated by tools/generate_fixtures.py",
        "# Columns: owner file layer channel width height depth fnv1a64",
        "# owner is 'composite' or 'layer'. The hash covers the channel samples",
        "# psd-core exposes: native big-endian 8/16-bit or binary32 bytes, with",
        "# 1-bit rows expanded to one 0/1 byte per sample.",
    ]
    key = lambda entry: (
        entry["file"],
        entry["layer"] or "",
        entry["channel"],
    )
    for entry in sorted(MODE_SOURCES, key=key):
        lines.append(
            "%s %s %s %d %d %d %d %016x"
            % (
                entry["owner"],
                entry["file"],
                entry["layer"] or "-",
                entry["channel"],
                entry["width"],
                entry["height"],
                entry["depth"],
                entry["fnv1a64"],
            )
        )
    (OUT / "mode_sources.txt").write_text("\n".join(lines) + "\n")


def source_plane(width: int, height: int, depth: int, seed: int):
    """Deterministic source plane with values that exercise native sample types."""
    if depth == 1:
        plane = np.zeros((height, width), dtype=np.uint8)
        for y in range(height):
            for x in range(width):
                plane[y, x] = (x * 3 + y * 5 + seed) % 2
        return plane
    if depth == 8:
        plane = np.zeros((height, width), dtype=np.uint8)
        for y in range(height):
            for x in range(width):
                plane[y, x] = (x * 67 + y * 29 + seed * 37) & 0xFF
        return plane
    if depth == 16:
        plane = np.zeros((height, width), dtype=np.uint16)
        for y in range(height):
            for x in range(width):
                plane[y, x] = (x * 12007 + y * 4001 + seed * 6553) % 65536
        return plane
    plane = np.zeros((height, width), dtype=np.float32)
    for y in range(height):
        for x in range(width):
            # Includes over-range and negative values: a reader must not clamp.
            plane[y, x] = ((x * 5 + y * 3 + seed * 7) % 29) / 8.0 - 0.5
    return plane


def mode_fixture(
    name: str,
    color_mode: ColorMode,
    width: int,
    height: int,
    depth: int,
    color_channels: int,
    alpha: bool,
    compression: Compression,
    color_mode_data: bytes = b"",
    version: int = 1,
    layers: int = 1,
) -> None:
    """One document with the given mode, depth, and layer/composite compression."""
    channels = color_channels + (1 if alpha else 0)
    composite_planes = [
        plane_bytes_for(
            source_plane(width, height, depth, 10 + index), width, height, depth
        )
        for index in range(channels)
    ]
    records = []
    verifications = []
    for layer_index in range(layers):
        array = np.stack(
            [
                source_plane(width, height, depth, 40 + layer_index * 10 + index)
                for index in range(channels)
            ],
            axis=2,
        )
        ids = list(range(color_channels)) + ([-1] if alpha else [])
        layer_channels = []
        for index, channel_id in enumerate(ids):
            payload = channel_payload(
                plane_bytes_for(array[:, :, index], width, height, depth),
                width,
                height,
                depth,
                compression,
                version,
            )
            layer_channels.append((channel_id, payload))
        records.append(
            (
                layer_record_bytes(
                    (0, 0, height, width),
                    layer_channels,
                    f"Channel{layer_index}",
                    tags=[(b"lyid", be32(200 + layer_index))],
                    version=version,
                ),
                [payload for _, payload in layer_channels],
            )
        )
        verifications.append((array, ids))
    build_psd(
        name,
        width,
        height,
        depth,
        color_mode,
        channels,
        color_mode_data,
        records,
        composite_planes,
        compression,
        version,
    )

    psd = PSDImage.open(OUT / name)
    header = psd._record.header
    assert (
        header.width,
        header.height,
        header.depth,
        int(header.color_mode),
        header.channels,
    ) == (width, height, depth, int(color_mode), channels), f"{name}: header"
    decoded = psd._record.image_data.get_data(header)
    assert len(decoded) == channels, f"{name}: composite plane count"
    ids = list(range(color_channels)) + ([-1] if alpha else [])
    for index, plane in enumerate(composite_planes):
        assert decoded[index] == plane, f"{name}: composite plane {index}"
        MODE_SOURCES.append(
            {
                "owner": "composite",
                "file": name,
                "layer": "",
                "channel": ids[index],
                "width": width,
                "height": height,
                "depth": depth,
                "fnv1a64": fnv1a64(expanded_samples(plane, width, height, depth)),
            }
        )
    by_name = {layer.name: layer for layer in psd}
    for layer_index, (array, plane_ids) in enumerate(verifications):
        layer = by_name[f"Channel{layer_index}"]
        expected = {}
        for index, channel_id in enumerate(plane_ids):
            expected[channel_id] = (array[:, :, index], width, height)
        verify_layer_channels(layer, name, depth, expected)


def make_color_mode_fixtures() -> None:
    palette = bytes(range(256)) + bytes((i * 3) & 0xFF for i in range(256)) + bytes(
        255 - i for i in range(256)
    )
    mode_fixture("cmyk8_raw.psd", ColorMode.CMYK, 4, 3, 8, 4, False, Compression.RAW)
    mode_fixture(
        "cmyk8_rle.psd", ColorMode.CMYK, 7, 5, 8, 4, True, Compression.RLE
    )
    mode_fixture(
        "cmyk8_zip.psd", ColorMode.CMYK, 6, 4, 8, 4, False, Compression.ZIP
    )
    mode_fixture(
        "cmyk16_zip.psd",
        ColorMode.CMYK,
        5,
        4,
        16,
        4,
        True,
        Compression.ZIP_WITH_PREDICTION,
    )
    mode_fixture("lab8_rle.psd", ColorMode.LAB, 6, 5, 8, 3, True, Compression.RLE)
    mode_fixture(
        "lab32_raw.psd", ColorMode.LAB, 5, 3, 32, 3, False, Compression.RAW
    )
    mode_fixture(
        "indexed8_rle.psd",
        ColorMode.INDEXED,
        9,
        4,
        8,
        1,
        False,
        Compression.RLE,
        color_mode_data=palette,
    )
    mode_fixture(
        "duotone8_raw.psd",
        ColorMode.DUOTONE,
        6,
        3,
        8,
        1,
        False,
        Compression.RAW,
        color_mode_data=b"\x00\x00\x00\x01" + bytes(range(1, 49)),
    )
    mode_fixture(
        "multichannel8_raw.psd",
        ColorMode.MULTICHANNEL,
        5,
        4,
        8,
        3,
        False,
        Compression.RAW,
    )
    mode_fixture(
        "multichannel16_rle.psd",
        ColorMode.MULTICHANNEL,
        6,
        3,
        16,
        4,
        False,
        Compression.RLE,
    )
    mode_fixture(
        "bitmap1_raw.psd", ColorMode.BITMAP, 10, 4, 1, 1, False, Compression.RAW
    )
    mode_fixture(
        "bitmap1_rle.psd", ColorMode.BITMAP, 13, 5, 1, 1, False, Compression.RLE
    )


def make_mode_malformed() -> None:
    """Malformed and ambiguous inputs for the new modes."""
    palette = bytes(range(256)) * 3
    mode_fixture(
        "indexed8_short_palette.psd",
        ColorMode.INDEXED,
        4,
        3,
        8,
        1,
        False,
        Compression.RAW,
        color_mode_data=palette[:12],
    )
    data = (OUT / "duotone8_raw.psd").read_bytes()
    patched = bytearray(data)
    # Color mode data length at offset 26; replace the 52 bytes of tone data
    # with a short opaque payload that cannot be a valid tone curve.
    length = struct.unpack_from(">I", patched, 26)[0]
    patched[30 : 30 + length] = (
        b"\x00\x00\x00\x01" + b"\xff\x13\x37\x11" + b"\x00" * (length - 8)
    )
    write("duotone8_bad_curve.psd", bytes(patched))

    data = (OUT / "bitmap1_raw.psd").read_bytes()
    write("bitmap1_bad_depth.psd", patch(data, [(22, be16(8))]))
    data = (OUT / "indexed8_rle.psd").read_bytes()
    write("indexed8_bad_depth.psd", patch(data, [(22, be16(16))]))
    data = (OUT / "cmyk8_raw.psd").read_bytes()
    write("cmyk8_bad_channels.psd", patch(data, [(12, be16(2))]))
    data = (OUT / "multichannel8_raw.psd").read_bytes()
    write("multichannel8_bad_depth.psd", patch(data, [(22, be16(1))]))
    data = (OUT / "cmyk8_raw.psd").read_bytes()
    write("unknown_mode.psd", patch(data, [(24, be16(5))]))

    # A bitmap-mode document whose merged data and layer channel claim ZIP
    # compression: the bits have no defined ZIP packing, so the reader reports
    # a diagnostic and leaves both undecoded rather than guessing.
    data = (OUT / "bitmap1_raw.psd").read_bytes()
    offset = image_data_offset(data)
    layer_channel = next(
        record
        for record in layer_channel_records(data)
        if record["id"] == 0 and record["payload_len"] > 0
    )
    write(
        "bitmap1_zip.psd",
        patch(
            data,
            [
                (offset, be16(Compression.ZIP)),
                (layer_channel["payload"] - 2, be16(Compression.ZIP)),
            ],
        ),
    )

    # Color mode data always has a 32-bit length, even in PSB. A length past
    # the end of the file must be reported as truncation, not allocated.
    data = (OUT / "indexed8_rle.psd").read_bytes()
    write(
        "indexed8_bad_palette_length.psd",
        patch(data, [(26, struct.pack(">I", 0x7FFFFFFF))]),
    )

    # A PSB whose layer-channel length claims more bytes than the section holds.
    base = (OUT / "rgb8_rle.psb").read_bytes()
    record = next(
        record
        for record in layer_channel_records(base)
        if record["payload_len"] > 0
    )
    write(
        "psb_bad_channel_length.psb",
        patch(base, [(record["length_offset"], struct.pack(">Q", 1 << 40))]),
    )


# --- AnimeEffects-importable differential corpus --------------------------
#
# AnimeEffects imports PSD v1 RGB 8-bit documents only, with raw or RLE
# channels. The corpus below covers the layer shapes it accepts: layered,
# flattened, and masked. tools/generate_fixtures.py records psd-tools' decoded
# channel bytes and structure in ae_corpus.txt; tests/test_ae_parity.cpp
# compares psd-core against it.

def ae_flattened(name: str, compression: Compression) -> None:
    width, height = 6, 5
    planes = [
        plane_bytes_for(source_plane(width, height, 8, 70 + index), width, height, 8)
        for index in range(3)
    ]
    build_psd(
        name,
        width,
        height,
        8,
        ColorMode.RGB,
        3,
        b"",
        [],
        planes,
        compression,
    )


def ae_masked(name: str) -> None:
    """RGB8 with a user mask and a separate real mask channel."""
    width, height, depth = 7, 5, 8
    color = np.stack(
        [source_plane(width, height, 8, 80 + index) for index in range(3)], axis=2
    )
    mask = source_plane(4, 3, 8, 90)
    real = source_plane(3, 2, 8, 91)
    mask_rect = (1, 2, 4, 6)
    real_rect = (0, 0, 2, 3)
    channels = []
    for index in range(3):
        channels.append(
            (
                index,
                channel_payload(
                    plane_bytes_for(color[:, :, index], width, height, depth),
                    width,
                    height,
                    depth,
                    Compression.RLE,
                    1,
                ),
            )
        )
    channels.append(
        (
            -2,
            channel_payload(
                plane_bytes_for(mask, 4, 3, depth), 4, 3, depth, Compression.RLE, 1
            ),
        )
    )
    channels.append(
        (
            -3,
            channel_payload(
                plane_bytes_for(real, 3, 2, depth), 3, 2, depth, Compression.RLE, 1
            ),
        )
    )
    record = layer_record_bytes(
        (0, 0, height, width),
        channels,
        "Masked",
        opacity=180,
        blend=b"mul ",
        clipping=1,
        flags=0,
        mask={
            "top": mask_rect[0],
            "left": mask_rect[1],
            "bottom": mask_rect[2],
            "right": mask_rect[3],
            "default": 0,
            "flags": 0x01 | 0x02 | 0x04,
            "real": True,
            "real_flags": 0x04,
            "real_default": 255,
            "real_top": real_rect[0],
            "real_left": real_rect[1],
            "real_bottom": real_rect[2],
            "real_right": real_rect[3],
        },
        tags=[
            (b"lyid", be32(700)),
            (b"luni", luni("Masked")),
        ],
    )
    nosamples = layer_record_bytes(
        (0, 0, 0, 0),
        [],
        "Empty",
        opacity=255,
        tags=[(b"lyid", be32(701))],
    )
    build_psd(
        name,
        width,
        height,
        depth,
        ColorMode.RGB,
        3,
        b"",
        [
            (record, [payload for _, payload in channels]),
            (nosamples, []),
        ],
        [
            plane_bytes_for(source_plane(width, height, 8, 92 + index), width, height, 8)
            for index in range(3)
        ],
        Compression.RLE,
    )


def escape_field(text: str) -> str:
    return (
        text.replace("%", "%25")
        .replace("\t", "%09")
        .replace("\n", "%0A")
        .replace("\r", "%0D")
    )


def mask_semantics(flags) -> str:
    bits = [
        flags.pos_relative_to_layer,
        flags.mask_disabled,
        flags.invert_mask,
        flags.user_mask_from_render,
        flags.parameters_applied,
    ]
    return "".join("1" if bit else "0" for bit in bits)


def ae_record(name: str) -> None:
    path = OUT / name
    psd = PSDImage.open(path)
    header = psd._record.header
    AE_CORPUS.append(
        {
            "kind": "file",
            "file": name,
            "version": header.version,
            "width": header.width,
            "height": header.height,
            "depth": header.depth,
            "mode": int(header.color_mode),
            "channels": header.channels,
            "compression": int(psd._record.image_data.compression),
            "layers": 0,  # filled after the tree walk below

        }
    )

    flat = []

    def walk(container, parent, depth):
        for layer in container:
            index = len(flat)
            flat.append((layer, parent, depth, index))
            if layer.is_group():
                walk(layer, index, depth + 1)

    walk(psd, -1, 0)
    AE_CORPUS[-1]["layers"] = len(flat)
    for layer, parent, depth, index in flat:
        record = layer._record
        mask_api = layer.mask
        mask = mask_api._data if mask_api is not None else None
        flags = record.flags
        flags_byte = (
            (1 if flags.transparency_protected else 0)
            | (0 if flags.visible else 2)
            | (4 if flags.obsolete else 0)
            | (8 if flags.photoshop_v5_later else 0)
            | (16 if flags.pixel_data_irrelevant else 0)
            | (32 if flags.undocumented_1 else 0)
            | (64 if flags.undocumented_2 else 0)
            | (128 if flags.undocumented_3 else 0)
        )
        entry = {
            "kind": "layer",
            "file": name,
            "index": index,
            "parent": parent,
            "depth": depth,
            "name": layer.name,
            "id": getattr(layer, "layer_id", None),
            "rect": (record.top, record.left, record.bottom, record.right),
            "opacity": record.opacity,
            "fill": layer.fill_opacity,
            "blend": bytes(layer.blend_mode).decode("latin-1"),
            "clipping": int(record.clipping),
            "flags": flags_byte,
            "group": layer.is_group(),
            "visible": int(layer.visible),
        }
        if mask is not None:
            entry["mask"] = {
                "rect": (mask.top, mask.left, mask.bottom, mask.right),
                "default": mask.background_color,
                "flags": mask_semantics(mask.flags),
                "real": mask.real_top is not None,
                "real_rect": tuple(
                    -1 if value is None else value
                    for value in (
                        mask.real_top,
                        mask.real_left,
                        mask.real_bottom,
                        mask.real_right,
                    )
                ),
                "real_default": mask.real_background_color,
                "real_flags": mask_semantics(mask.real_flags)
                if mask.real_flags is not None
                else "",
            }
        AE_CORPUS.append(entry)

        for info, data in zip(record.channel_info, layer._channels):
            channel_id = int(info.id)
            if channel_id == -2 and mask is not None:
                channel_width = mask.right - mask.left
                channel_height = mask.bottom - mask.top
            elif channel_id == -3 and mask is not None and mask.real_top is not None:
                channel_width = mask.real_right - mask.real_left
                channel_height = mask.real_bottom - mask.real_top
            else:
                channel_width = record.right - record.left
                channel_height = record.bottom - record.top
            if len(data.data) == 0:
                continue
            decoded = data.get_data(channel_width, channel_height, psd.depth, 1)
            AE_CORPUS.append(
                {
                    "kind": "channel",
                    "file": name,
                    "layer": index,
                    "id": channel_id,
                    "width": channel_width,
                    "height": channel_height,
                    "fnv1a64": fnv1a64(decoded),
                }
            )

    planes = psd._record.image_data.get_data(header)
    for index, plane in enumerate(planes):
        AE_CORPUS.append(
            {
                "kind": "composite",
                "file": name,
                "index": index,
                "width": header.width,
                "height": header.height,
                "fnv1a64": fnv1a64(plane),
            }
        )


def make_ae_corpus() -> None:
    ae_flattened("ae_flattened_rgb8_raw.psd", Compression.RAW)
    ae_flattened("ae_flattened_rgb8_rle.psd", Compression.RLE)
    ae_masked("ae_masked_rgb8_rle.psd")
    for name in (
        "rgb8_raw.psd",
        "rgb8_rle.psd",
        "resources.psd",
        "ae_flattened_rgb8_raw.psd",
        "ae_flattened_rgb8_rle.psd",
        "ae_masked_rgb8_rle.psd",
    ):
        ae_record(name)


def write_ae_corpus() -> None:
    lines = [
        "# psd-core AnimeEffects-importable corpus ground truth.",
        "# Generated by tools/generate_fixtures.py from psd-tools' decode of",
        "# each file (PSD v1, RGB, 8-bit, raw/RLE, layered/flattened/masked).",
        "# Fields are tab separated; %XX escapes a tab, newline, or percent.",
        "# file\tversion\twidth\theight\tdepth\tmode\tchannels\tcompression\tlayers",
    ]
    for entry in AE_CORPUS:
        if entry["kind"] == "file":
            lines.append(
                "\t".join(
                    [
                        "file",
                        escape_field(entry["file"]),
                        str(entry["version"]),
                        str(entry["width"]),
                        str(entry["height"]),
                        str(entry["depth"]),
                        str(entry["mode"]),
                        str(entry["channels"]),
                        str(entry["compression"]),
                        str(entry["layers"]),
                    ]
                )
            )
        elif entry["kind"] == "layer":
            fields = [
                "layer",
                escape_field(entry["file"]),
                str(entry["index"]),
                str(entry["parent"]),
                str(entry["depth"]),
                escape_field(entry["name"]),
                str(-1 if entry["id"] is None else entry["id"]),
                *[str(value) for value in entry["rect"]],
                str(entry["opacity"]),
                str(entry["fill"]),
                escape_field(entry["blend"]),
                str(entry["clipping"]),
                str(entry["flags"]),
                "1" if entry["group"] else "0",
                str(entry["visible"]),
            ]
            mask = entry.get("mask")
            if mask is None:
                fields.append("0")
            else:
                fields.append("1")
                fields.extend(str(value) for value in mask["rect"])
                fields.append(str(mask["default"]))
                fields.append(mask["flags"])
                fields.append("1" if mask["real"] else "0")
                fields.extend(str(value) for value in mask["real_rect"])
                fields.append(
                    str(-1 if mask["real_default"] is None else mask["real_default"])
                )
                fields.append(mask["real_flags"] or "-")
            lines.append("\t".join(fields))
        elif entry["kind"] == "channel":
            lines.append(
                "\t".join(
                    [
                        "channel",
                        escape_field(entry["file"]),
                        str(entry["layer"]),
                        str(entry["id"]),
                        str(entry["width"]),
                        str(entry["height"]),
                        "%016x" % entry["fnv1a64"],
                    ]
                )
            )
        else:
            lines.append(
                "\t".join(
                    [
                        "composite",
                        escape_field(entry["file"]),
                        str(entry["index"]),
                        str(entry["width"]),
                        str(entry["height"]),
                        "%016x" % entry["fnv1a64"],
                    ]
                )
            )
    (OUT / "ae_corpus.txt").write_text("\n".join(lines) + "\n")


# --- ZIP and ZIP-with-prediction channel fixtures -------------------------
#
# The reader decodes compression 2 (zlib) and 3 (zlib plus the per-row delta
# prediction Photoshop applies at 16 and 32 bits). The source arrays below are
# deterministic and deliberately use deltas that wrap at the sample width, so
# a decoder that treats the sums as wider signed values fails the comparison.
# Each fixture's channel samples are recorded in zip_sources.txt from these
# arrays and cross-checked at authoring time with psd-tools, an independent
# zlib and prediction implementation.

ZIP_SOURCES: list[dict] = []


def fnv1a64(data: bytes) -> int:
    value = 0xCBF29CE484222325
    for byte in data:
        value ^= byte
        value = (value * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return value


def plane_bytes(plane, depth: int) -> bytes:
    """Native big-endian sample bytes for one plane."""
    if depth == 8:
        return np.asarray(plane).astype(np.uint8).tobytes()
    if depth == 16:
        return np.asarray(plane).astype(">u2").tobytes()
    return np.asarray(plane).astype(">f4").tobytes()


def source_entry(plane, depth: int, file: str, layer: str, channel: int) -> dict:
    data = plane_bytes(plane, depth)
    height, width = np.asarray(plane).shape
    return {
        "file": file,
        "layer": layer,
        "channel": channel,
        "width": int(width),
        "height": int(height),
        "fnv1a64": fnv1a64(data),
    }


def zip_plane(width: int, height: int, depth: int, seed: int):
    """One deterministic source plane with wrapping row deltas."""
    if depth == 8:
        plane = np.zeros((height, width), dtype=np.uint8)
    elif depth == 16:
        plane = np.zeros((height, width), dtype=np.uint16)
    else:
        plane = np.zeros((height, width), dtype=np.float32)
    for y in range(height):
        for x in range(width):
            if depth == 8:
                plane[y, x] = (x * 97 + y * 31 + seed * 53) & 0xFF
            elif depth == 16:
                plane[y, x] = (x * 30001 + y * 1103 + seed * 7919) % 65536
            else:
                plane[y, x] = ((x * 5 + y * 3 + seed * 11) % 33) / 32.0
    return plane


def zip_planes(width: int, height: int, depth: int, count: int, seed: int):
    return [zip_plane(width, height, depth, seed + index) for index in range(count)]


def zip_array(planes):
    return np.stack(planes, axis=2)


def write_zip_sources() -> None:
    """Record the source samples the C++ tests must reproduce byte-exactly."""
    lines = [
        "# psd-core ZIP fixture sources -- generated by tools/generate_fixtures.py",
        "# Columns: owner file layer channel width height fnv1a64",
        "# owner is 'composite' or 'layer'; the hash covers the decoded channel",
        "# samples in PSD's native big-endian 8/16-bit or binary32 order.",
    ]
    key = lambda entry: (entry["file"], entry["layer"], entry["channel"])
    for entry in sorted(ZIP_SOURCES, key=key):
        owner = "layer" if entry["layer"] else "composite"
        lines.append(
            "%s %s %s %d %d %d %016x"
            % (
                owner,
                entry["file"],
                entry["layer"] or "-",
                entry["channel"],
                entry["width"],
                entry["height"],
                entry["fnv1a64"],
            )
        )
    (OUT / "zip_sources.txt").write_text("\n".join(lines) + "\n")


def image_data_offset(data: bytes) -> int:
    """Offset of the merged image data section (its compression field)."""
    assert data[:4] == b"8BPS"
    version = struct.unpack_from(">H", data, 4)[0]
    position = 26
    color_mode_length = struct.unpack_from(">I", data, position)[0]
    position += 4 + color_mode_length
    resource_length = struct.unpack_from(">I", data, position)[0]
    position += 4 + resource_length
    if version == 1:
        layer_length = struct.unpack_from(">I", data, position)[0]
        position += 4 + layer_length
    else:
        layer_length = struct.unpack_from(">Q", data, position)[0]
        position += 8 + layer_length
    return position


def layer_channel_records(data: bytes) -> list[dict]:
    """Channel payload spans of a PSD/PSB whose layer info is not in Lr16."""
    version = struct.unpack_from(">H", data, 4)[0]
    position = 26
    color_mode_length = struct.unpack_from(">I", data, position)[0]
    position += 4 + color_mode_length
    resource_length = struct.unpack_from(">I", data, position)[0]
    position += 4 + resource_length
    if version == 1:
        layer_length = struct.unpack_from(">I", data, position)[0]
        position += 4
    else:
        layer_length = struct.unpack_from(">Q", data, position)[0]
        position += 8
    if layer_length == 0:
        return []
    info_length = (
        struct.unpack_from(">Q", data, position)[0]
        if version == 2
        else struct.unpack_from(">I", data, position)[0]
    )
    position += 8 if version == 2 else 4
    info_end = position + info_length
    count = struct.unpack_from(">h", data, position)[0]
    position += 2
    specs: list[list[tuple[int, int]]] = []
    for _ in range(abs(count)):
        position += 16  # rectangle
        channel_count = struct.unpack_from(">H", data, position)[0]
        position += 2
        channels = []
        for _ in range(channel_count):
            channel_id = struct.unpack_from(">h", data, position)[0]
            length_offset = position + 2
            if version == 2:
                length = struct.unpack_from(">Q", data, position + 2)[0]
                position += 10
            else:
                length = struct.unpack_from(">I", data, position + 2)[0]
                position += 6
            channels.append((channel_id, length, length_offset))
        position += 12  # blend signature/key, opacity, clipping, flags, filler
        extra_length = struct.unpack_from(">I", data, position)[0]
        position += 4 + extra_length
        specs.append(channels)
    assert position <= info_end, "layer records overrun their section"
    records = []
    for channels in specs:
        for channel_id, length, length_offset in channels:
            assert length >= 2, "channel data is shorter than its compression field"
            compression = struct.unpack_from(">H", data, position)[0]
            records.append(
                {
                    "id": channel_id,
                    "compression": compression,
                    "length_offset": length_offset,
                    "payload": position + 2,
                    "payload_len": length - 2,
                }
            )
            position += length
    return records


def inflate_streams(data: bytes) -> list[bytes]:
    """Inflate consecutive zlib streams, as both composite framings store."""
    streams = []
    position = 0
    while position < len(data):
        decompressor = zlib.decompressobj()
        output = decompressor.decompress(data[position:])
        consumed = len(data) - position - len(decompressor.unused_data)
        if consumed <= 0:
            break
        streams.append(output)
        position += consumed
        if not decompressor.unused_data:
            break
    return streams


def composite_channel_ids(header) -> list[int]:
    """Merged-image channel ids the way the reader assigns them.

    The channel after the color channels is the alpha channel (-1), not an
    extra color plane; further channels keep their index.
    """
    color_channels = 3 if header.color_mode == 3 else 1
    ids = []
    for index in range(header.channels):
        if index < color_channels:
            ids.append(index)
        elif index == color_channels:
            ids.append(-1)
        else:
            ids.append(index)
    return ids


def verify_zip_fixture(
    name: str,
    width: int,
    height: int,
    depth: int,
    layers: list[tuple[str, object, tuple[int, ...]]],
    composite_planes: list,
    framing: str = "single",
) -> None:
    """Check a saved fixture with psd-tools, then record its source samples."""
    path = OUT / name
    data = path.read_bytes()
    psd = PSDImage.open(path)
    header = psd._record.header
    assert (header.width, header.height, header.depth) == (width, height, depth)
    assert header.channels == len(composite_planes), "composite plane count"

    by_name: dict[str, object] = {}

    def collect(container) -> None:
        for layer in container:
            by_name[layer.name] = layer
            if layer.is_group():
                collect(layer)

    collect(psd)
    for layer_name, array, channel_ids in layers:
        assert " " not in layer_name, "zip_sources.txt columns are space separated"
        layer = by_name.get(layer_name)
        assert layer is not None, f"{name}: layer {layer_name} missing"
        decoded = layer.numpy()
        if depth == 8:
            checked = (decoded * 255.0).round().astype(np.uint8)
            expected = np.asarray(array).astype(np.uint8)
        elif depth == 16:
            checked = (decoded * 65535.0).round().astype(np.uint16)
            expected = np.asarray(array).astype(np.uint16)
        else:
            checked = decoded.astype(np.float32)
            expected = np.asarray(array).astype(np.float32)
        assert np.array_equal(checked, expected), f"{name}: {layer_name} pixels"
        for index, channel_id in enumerate(channel_ids):
            ZIP_SOURCES.append(
                source_entry(array[:, :, index], depth, name, layer_name, channel_id)
            )

    offset = image_data_offset(data)
    compression = struct.unpack_from(">H", data, offset)[0]
    prediction = compression == Compression.ZIP_WITH_PREDICTION
    assert compression in (Compression.ZIP, Compression.ZIP_WITH_PREDICTION)
    streams = inflate_streams(data[offset + 2 :])
    plane_size = width * height * (depth // 8)
    if framing == "single":
        assert len(streams) == 1, f"{name}: expected one composite stream"
        joined = streams[0]
        if prediction:
            joined = decode_prediction(joined, width, height * len(composite_planes), depth)
        decoded_planes = [
            joined[index * plane_size : (index + 1) * plane_size]
            for index in range(len(composite_planes))
        ]
    else:
        assert len(streams) == len(composite_planes), f"{name}: per-plane streams"
        decoded_planes = [
            decode_prediction(stream, width, height, depth) if prediction else stream
            for stream in streams
        ]
    ids = composite_channel_ids(header)
    for index, plane in enumerate(composite_planes):
        assert decoded_planes[index] == plane_bytes(plane, depth), (
            f"{name}: composite plane {index} mismatch"
        )
        ZIP_SOURCES.append(source_entry(plane, depth, name, "", ids[index]))


def zip_layer_fixture(
    name: str,
    mode: str,
    width: int,
    height: int,
    depth: int,
    composite_compression: Compression,
    version: int = 1,
    mask: bool = False,
) -> None:
    """RGBA or gray+alpha layers in ZIP and ZIP-with-prediction, plus composite."""
    psd = PSDImage.new(mode, (width, height), depth=depth, compression=Compression.RAW)
    color_channels = 3 if mode == "RGBA" else 1
    layer_planes = color_channels + 1
    layer_a = zip_array(zip_planes(width, height, depth, layer_planes, 0))
    layer_b = zip_array(zip_planes(width, height, depth, layer_planes, layer_planes))
    channel_ids = tuple(range(color_channels)) + (-1,)

    zipped = PixelLayer.fromarray(
        layer_a, psd, name="Zip", compression=Compression.ZIP
    )
    add_id(zipped, 820)
    predicted = PixelLayer.fromarray(
        layer_b, psd, name="ZipPred", compression=Compression.ZIP_WITH_PREDICTION
    )
    add_id(predicted, 821)
    layers = [("Zip", layer_a, channel_ids), ("ZipPred", layer_b, channel_ids)]
    if mask:
        mask_values = np.zeros((2, 3), dtype=np.uint8)
        mask_values[:, :] = [[0, 96, 192], [255, 128, 64]]
        predicted.create_mask(
            Image.fromarray(mask_values, "L"),
            top=1,
            left=2,
            compression=Compression.ZIP,
        )
        mask_entry = source_entry(mask_values, 8, name, "ZipPred", -2)
    else:
        mask_entry = None

    composite_planes = zip_planes(width, height, depth, psd.channels, 40)
    psd._record.image_data.compression = composite_compression
    psd._record.image_data.set_data(
        [plane_bytes(plane, depth) for plane in composite_planes],
        psd._record.header,
    )
    save(psd, name, version=version)
    if mask:
        raw = (OUT / name).read_bytes()
        mask_records = [
            record for record in layer_channel_records(raw) if record["id"] == -2
        ]
        assert len(mask_records) == 1, f"{name}: expected one mask channel"
        mask_record = mask_records[0]
        assert (
            mask_record["compression"] == Compression.ZIP
        ), f"{name}: mask is not ZIP compressed"
        start = mask_record["payload"]
        mask_payload = raw[start : start + mask_record["payload_len"]]
        assert zlib.decompress(mask_payload) == mask_values.tobytes(), (
            f"{name}: mask samples"
        )
    verify_zip_fixture(
        name, width, height, depth, layers, composite_planes, framing="single"
    )
    if mask_entry is not None:
        assert mask_entry["width"] == 3 and mask_entry["height"] == 2
        ZIP_SOURCES.append(mask_entry)


def zip_composite_fixture(
    name: str,
    depth: int,
    width: int,
    height: int,
    prediction: bool,
    version: int = 1,
) -> None:
    """A layerless document whose merged data is one zlib stream per plane.

    Photoshop's specification does not state how the merged image plane streams
    are framed. psd-tools writes one stream for all planes; a per-channel
    compressor produces one stream per plane. The reader accepts both, and this
    fixture covers the per-plane framing.
    """
    psd = PSDImage.new("RGB", (width, height), depth=depth, compression=Compression.RAW)
    planes = zip_planes(width, height, depth, 3, 60)
    psd._record.image_data.compression = Compression.RAW
    psd._record.image_data.set_data(
        [plane_bytes(plane, depth) for plane in planes], psd._record.header
    )
    psd._record.header.version = version
    psd._updated = False
    base = OUT / (name + ".base")
    psd.save(base)
    data = base.read_bytes()
    base.unlink()
    offset = image_data_offset(data)
    codec = Compression.ZIP_WITH_PREDICTION if prediction else Compression.ZIP
    streams = []
    for plane in planes:
        raw = plane_bytes(plane, depth)
        if prediction:
            raw = encode_prediction(raw, width, height, depth)
        streams.append(zlib.compress(raw))
    write(name, data[:offset] + struct.pack(">H", codec) + b"".join(streams))
    verify_zip_fixture(
        name, width, height, depth, [], planes, framing="per_channel"
    )


def make_zip_channels() -> None:
    zip_layer_fixture(
        "zip8_rgb.psd", "RGBA", 7, 5, 8, Compression.ZIP, mask=True
    )
    zip_layer_fixture("zip8_gray.psd", "L", 6, 4, 8, Compression.ZIP_WITH_PREDICTION)
    zip_layer_fixture(
        "zip16_rgb.psd", "RGBA", 7, 5, 16, Compression.ZIP_WITH_PREDICTION
    )
    zip_layer_fixture(
        "zip16_rgb.psb", "RGBA", 7, 5, 16, Compression.ZIP_WITH_PREDICTION, version=2
    )
    zip_layer_fixture("zip16_gray.psd", "L", 6, 4, 16, Compression.ZIP)
    zip_layer_fixture(
        "zip32_rgb.psd", "RGBA", 5, 4, 32, Compression.ZIP_WITH_PREDICTION
    )
    zip_layer_fixture(
        "zip32_rgb.psb", "RGBA", 5, 4, 32, Compression.ZIP, version=2
    )
    zip_composite_fixture("zip_composite_per_plane.psd", 8, 5, 3, False)
    zip_composite_fixture("zip_composite_per_plane_pred.psd", 16, 5, 3, True)
    zip_group_fixture()


def zip_group_fixture() -> None:
    """A group whose undefined (zero-area) channels carry a ZIP code.

    Photoshop stores the document's layer compression in group records even
    though a group has no samples. A reader must not try to inflate the empty
    payload; the channels decode to zero-sized data like raw and RLE ones do.
    """
    psd = PSDImage.new("RGBA", (6, 4), depth=8, compression=Compression.RAW)
    group = Group.new(psd, name="Outer")
    psd.append(group)
    add_id(group, 830)
    source = zip_array(zip_planes(6, 4, 8, 4, 3))
    layer = PixelLayer.fromarray(
        source, group, name="Zip", compression=Compression.ZIP_WITH_PREDICTION
    )
    add_id(layer, 831)
    composite_planes = zip_planes(6, 4, 8, 4, 43)
    psd._record.image_data.compression = Compression.ZIP
    psd._record.image_data.set_data(
        [plane_bytes(plane, 8) for plane in composite_planes],
        psd._record.header,
    )
    save(psd, "zip8_group.psd")

    data = (OUT / "zip8_group.psd").read_bytes()
    patched = bytearray(data)
    patched_channels = 0
    for record in layer_channel_records(data):
        if record["payload_len"] == 0:
            struct.pack_into(
                ">H", patched, record["payload"] - 2, Compression.ZIP_WITH_PREDICTION
            )
            patched_channels += 1
    assert patched_channels >= 4, "group channels were not found"
    write("zip8_group.psd", bytes(patched))
    verify_zip_fixture(
        "zip8_group.psd", 6, 4, 8, [("Zip", source, (0, 1, 2, -1))], composite_planes
    )


def make_zip_malformed() -> None:
    """Corrupt ZIP streams for the error paths of the new decoder."""
    data = (OUT / "zip8_rgb.psd").read_bytes()
    records = layer_channel_records(data)
    color = next(record for record in records if record["id"] == 0)
    expected = 7 * 5
    assert color["payload_len"] >= 20

    def replace(payload: bytes) -> bytes:
        assert len(payload) <= color["payload_len"]
        padded = payload + b"\x00" * (color["payload_len"] - len(payload))
        start = color["payload"]
        return data[:start] + padded + data[start + len(padded) :]

    broken_header = bytearray(data)
    broken_header[color["payload"]] = 0x00
    write("bad_zip_layer_stream.psd", bytes(broken_header))
    write("short_zip_layer.psd", replace(zlib.compress(bytes(expected - 1))))
    write("oversized_zip_layer.psd", replace(zlib.compress(bytes(expected + 1))))

    base = (OUT / "zip_composite.psd").read_bytes()
    offset = image_data_offset(base)
    payload = len(base) - offset - 2
    write("truncated_zip_composite.psd", base[:-6])
    assert payload > 6
    write(
        "corrupt_zip_composite.psd",
        base[: offset + 2] + b"\x00" * payload,
    )
    # zip_composite.psd is 4 x 3 RGB at depth 8: 36 sample bytes.
    write(
        "oversized_zip_composite.psd",
        base[:offset] + struct.pack(">H", Compression.ZIP) + zlib.compress(bytes(37)),
    )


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
    # An RGB-shaped file whose header claims CMYK with four planes: the mode
    # is accepted, the composite runs out of data at the fourth plane, and the
    # read must fail as truncated rather than mixing plane data.
    write(
        "cmyk8_missing_plane.psd",
        patch(base, [(12, be16(4)), (24, be16(4))]),
    )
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
        if not path.is_file() or path.suffix in (".json", ".txt"):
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
    make_zip_channels()
    make_zip_malformed()
    make_1x1()
    make_malformed()
    make_color_mode_fixtures()
    make_mode_malformed()
    make_ae_corpus()
    write_zip_sources()
    write_mode_sources()
    write_ae_corpus()
    make_manifest()
    for path in sorted(OUT.glob("*")):
        print(f"{path.name:28s} {path.stat().st_size:8d}")


if __name__ == "__main__":
    main()
