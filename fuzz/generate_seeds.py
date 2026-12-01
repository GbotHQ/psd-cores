#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Generate deterministic structural seeds for the psd-core fuzz campaign.

The fixture corpus covers real-world block layouts. These seeds add shapes that
byte mutation rarely reaches: deeply nested groups (reader depth repair) and
extreme rectangle corners (saturating Rect accessors).
"""
import struct
import sys
import zlib
from pathlib import Path


def u16(value):
    return struct.pack(">H", value)


def u32(value):
    return struct.pack(">I", value)


def i32(value):
    return struct.pack(">i", value)


def layer_record(rect, divider=None):
    top, left, bottom, right = rect
    record = i32(top) + i32(left) + i32(bottom) + i32(right)
    record += u16(0)  # channel count
    record += b"8BIM" + b"norm" + bytes([255, 0, 0, 0])
    extra = u32(0) + u32(0)  # mask length, blending ranges length
    extra += b"\x00" + bytes(3)  # empty Pascal name plus 4-byte padding
    if divider is not None:
        extra += b"8BIM" + b"lsct" + u32(4) + u32(divider)
    return record + u32(len(extra)) + extra


def nested_groups_with_leaf(levels):
    body = u16(2 * levels + 1)
    for _ in range(levels):
        body += layer_record((0, 0, 0, 0), 3)
    body += layer_record((0, 0, 1, 1))
    for _ in range(levels):
        body += layer_record((0, 0, 0, 0), 1)
    while len(body) % 4:
        body += b"\x00"
    return psd(body)


def psd(layer_info, composite=True):
    file = b"8BPS" + u16(1) + bytes(6)
    file += u16(1) + u32(1) + u32(1) + u16(8) + u16(1)
    file += u32(0) + u32(0)  # color mode and image resources
    layer_and_mask = u32(len(layer_info)) + layer_info + u32(0)
    file += u32(len(layer_and_mask)) + layer_and_mask
    if composite:
        file += u16(0) + b"\x00"
    return file


def nested_groups(levels):
    body = u16(2 * levels)
    for _ in range(levels):
        body += layer_record((0, 0, 0, 0), 3)
    for _ in range(levels):
        body += layer_record((0, 0, 0, 0), 1)
    while len(body) % 4:
        body += b"\x00"
    return psd(body)


def zip_prediction(data, width, height):
    """8-bit PSD ZIP prediction: per-row byte delta."""
    out = bytearray()
    for row in range(height):
        line = data[row * width:(row + 1) * width]
        previous = 0
        for value in line:
            out.append((value - previous) & 0xFF)
            previous = value
    return bytes(out)


def zip_document(compression, prediction, width=2, height=2):
    """A 2x2 grayscale PSD whose merged image is one zlib stream."""
    pixels = bytes([0, 64, 128, 255])
    raw = zip_prediction(pixels, width, height) if prediction else pixels
    file = b"8BPS" + u16(1) + bytes(6)
    file += u16(1) + u32(height) + u32(width) + u16(8) + u16(1)
    file += u32(0) + u32(0)  # color mode and image resources
    file += u32(0)  # empty layer and mask section
    file += u16(compression) + zlib.compress(raw)
    return file


def zip_bomb_document():
    """A 64x64 ZIP composite that inflates to a single byte.

    Exercises the declared-size check: the stream must not be padded out to
    the channel size, and the memory budget is charged before inflating.
    """
    file = b"8BPS" + u16(1) + bytes(6)
    file += u16(1) + u32(64) + u32(64) + u16(8) + u16(1)
    file += u32(0) + u32(0) + u32(0)
    file += u16(2) + zlib.compress(b"\x00")
    return file


def main():
    if len(sys.argv) != 2:
        print("usage: generate_seeds.py <output-directory>", file=sys.stderr)
        return 2
    output = Path(sys.argv[1])
    output.mkdir(parents=True, exist_ok=True)

    (output / "nested_groups_16.psd").write_bytes(nested_groups(16))
    # 129 levels: one level past psd::kMaxLayerDepth.
    (output / "deep_nesting_129.psd").write_bytes(nested_groups(129))
    # A leaf inside the deepest allowed group must be flattened, not nested.
    (output / "deep_group_leaf_128.psd").write_bytes(
        nested_groups_with_leaf(128)
    )

    extreme = u16(1) + layer_record(
        (0, -2**31, 1, 2**31 - 1)
    )
    while len(extreme) % 4:
        extreme += b"\x00"
    (output / "extreme_rect.psd").write_bytes(psd(extreme))

    (output / "zip_composite_8.psd").write_bytes(zip_document(2, False))
    (output / "zip_prediction_8.psd").write_bytes(zip_document(3, True))
    (output / "zip_bomb_64x64.psd").write_bytes(zip_bomb_document())
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
