# psd-cores — shared PSD reader/writer

**Status:** P0/P1/P2 complete; P4 breadth and lazy/streaming channel decode complete; the optional `compose` module remains a sketch (0.2.0).

**Repository:** `~/dev/psd-cores`  
**Library/package:** `psd-core` (`psd-core::psd-core`)  
**License:** BSD-2-Clause (see `LICENSE`, SPDX headers in every source file).  
**Consumers:** Sunder (`~/dev/sunder`), Mica (`~/dev/3d-anime/mica`), AnimeEffects (`~/dev/AnimeEffects`).

This repository is the source of truth for PSD/PSB parsing and writing. Consumer
projects consume it from source (a vendored snapshot with
`add_subdirectory()`, or `FetchContent` at a pinned tag) or as an installed
`find_package(psd-core CONFIG)` package; source consumption is the primary,
CI-tested path. Consumers do not embed a second PSD implementation.

Building psd-core requires a C++20 compiler. zlib is needed only for ZIP
channel decoding, which is an optional feature (section 1.3).

## 1. Purpose

One neutral PSD/PSB library that is at least as capable as the three current
approaches, without inheriting their app-specific policy:

- **Mica** has a broad native reader but writes an 8-bit Mica package and skips
  layer kinds its 3D model cannot represent.
- **Sunder** needs 8/16-bit tiled import and round-trip export with stable IDs
  and a sidecar for app-only state.
- **AnimeEffects** has a neutral `PSDFormat`-style model and a writer, but its
  reader is older, limited to raw/RLE channels, and the project is GPLv3.

The library owns the format model and the reader/writer. Each consumer owns an
adapter that maps the neutral model to its own document, caps, rasterization,
and output formats.

## 1.1 Implementation status (0.2.0)

| Area | 0.2.0 |
|---|---|
| PSD v1 / PSB v2 headers | Read/write; version, channels, dimensions, depth, mode |
| Color modes | Read and write Bitmap (depth 1), Grayscale, Indexed, RGB, CMYK, Multichannel, Duotone, and Lab |
| Channel depths | Read/write 8, 16, and 32-bit; 32-bit samples are native big-endian IEEE-754 binary32; 1-bit Bitmap samples are expanded to one byte per 0/1 sample (section 1.4) |
| Channel compression | Read raw, RLE, ZIP, and ZIP-with-prediction for layer, mask, and merged-image channels at 8/16/32 bits; read raw and RLE at 1 bit. Write all four at 8/16/32 and raw/RLE at 1 bit (section 1.3) |
| Merged composite | Read in every mode and depth; one zlib stream or one per plane; written from caller-supplied data |
| Color mode data | Preserved byte-for-byte. Indexed has a typed color-table accessor; Duotone ink/tone data is opaque and diagnosed as such |
| Sample-depth conversion | Explicit `WriteOptions::sampleConversion = SampleConversion::Rescale`: 8<->16 and 32->8/16 with documented rounding (section 1.5). No conversion otherwise |
| Optional ZIP/shared builds | `PSD_CORE_ENABLE_ZIP=OFF` removes zlib; shared builds carry `SOVERSION` (section 1.3) |
| Layer records | Rects, blend mode, opacity, fill opacity, clipping, flags, IDs (`lyid`), names (`luni`), section dividers, groups |
| Layer masks | `-2`/`-3` rects/flags; user and real mask flags have semantic accessors; mask parameters preserved as raw bytes |
| Unknown additional-info/resource blocks | Preserved byte-for-byte with diagnostics where interpretation is skipped |
| Image resources, ICC (1039), resolution (1005) | Read; all blocks exposed |
| Writer | PSD/PSB in all eight modes; 1/8/16/32-bit output as the mode allows; pixel layers, groups, masks, IDs/names, blend/opacity/fill/clipping/flags; raw, RLE, ZIP, and ZIP-with-prediction channels; 16/32-bit layer records in `Lr16`/`Lr32` |
| Writer unknown blocks | Resources, global additional-info, layer additional-info, blending ranges, and mask extras preserved; dropped blocks reported when `preserveUnknown` is false |
| Writer destination safety | Full validation/encoding in memory; path writes use a same-directory temporary and rename, so failures leave the destination untouched |
| Memory budget | Eager decode bounded by `ReadOptions::memoryBudget` (default 1 GiB), and lazy per-channel decode where each call is charged its own budget |
| Lazy channel decode | `ReadOptions::lazyChannels` records payload spans without pixels; `psd::Reader` and `psd::decodeChannel` decode one channel or layer at a time, byte-identical to the eager path (section 1.7) |
| Parser safety limits | `kMaxLayerDepth` 128 (deeper groups flattened with a diagnostic); diagnostics capped at 4096 items / 1 KiB message / 512-byte path; saturating `Rect` accessors; 1-bit rows bounded by `(width+7)/8` |
| Fuzzing | libFuzzer reader and writer round-trip targets under `fuzz/`; bounded campaign and minimized regressions (section 8.1) |

`ReadOptions::decodeChannels` and `decodeComposite` let a caller skip pixel
decode while keeping structure. Over-budget reads fail with
`ErrorCode::MemoryBudgetExceeded` instead of returning partially decoded data.
Lazy/streaming channel decode is implemented on top of the same channel spans
(section 1.7).

Tests live in `tests/`, fixtures in `tests/fixtures/` with a SHA-256
`manifest.json`; `tools/generate_fixtures.py` regenerates them at authoring
time with psd-tools. Tests do not invoke Python.

Development validation also parsed the 59 PSDs present in the consumer
checkouts (Sunder/Mica/AnimeEffects/see-through). Layer tree structure matched
psd-tools exactly, and every decoded raw/RLE channel had the same FNV-1a hash;
the only extra channels exposed were the zero-area channels on group records.
The 0.2.0 corpus run repeats this over the same tree (section 8.3).

### 1.2 Writer

The writer serializes the neutral model back to PSD or PSB:

| Feature | 0.2.0 |
|---|---|
| Formats | PSD v1 and PSB v2 |
| Color modes | Bitmap, Grayscale, Indexed, RGB, CMYK, Multichannel, Duotone, and Lab |
| Depths | 8/16/32-bit for Grayscale, RGB, CMYK, Multichannel, Duotone, and Lab; 8-bit for Indexed; 1-bit for Bitmap |
| Sample conversion | Only when `WriteOptions::sampleConversion` is `Rescale` (section 1.5) |
| Layers | Pixel layers, nested groups (open/closed section records), IDs, Unicode names, visibility flags, opacity, fill opacity, blend fourcc, clipping |
| Masks | `-2`/`-3` rectangles and flags; mask parameter bytes preserved |
| Channels | Raw, RLE, ZIP, and ZIP-with-prediction for layers and the merged composite at 8/16/32 bits; raw and RLE at 1 bit |
| Color mode data | Written verbatim from `Document::colorModeData`; an Indexed document needs its 768-byte color table |
| Unknown data | Image resources, global/layer additional-info blocks, blending ranges, mask extras, color-mode data, and global layer mask data preserved byte-for-byte |
| Composite | Caller-supplied `Document::composite`; a missing composite fails with `NotImplemented` unless `writeComposite` is false |
| Explicit failures | Missing/undecoded channel data, inconsistent masks/rectangles, a depth change without `Rescale`, an undefined conversion pair, a 1-bit ZIP channel, an Indexed document without a palette, and a 1-bit sample value other than 0/1 |

16-bit layer records are written in an `Lr16` global additional-info block and
32-bit records in `Lr32`; 8-bit and 1-bit records stay in the layer info
section. Layer IDs, names, fill opacity, and section dividers are regenerated
from model fields; interpreted source blocks are not duplicated. Unknown
blocks are emitted verbatim when `preserveUnknown` is true and reported through
`Diagnostics` when omitted. Path writes serialize fully before creating a
same-directory temporary and renaming it, so a failed write does not create a
partial destination.

ZIP output uses one zlib stream per layer channel and one stream for the whole
merged composite (the framing psd-tools writes and the reader probes for);
prediction is applied per row over the plane rows, which is identical for the
single-stream framing. A caller can round-trip a ZIP fixture without touching
its compression.

The writer round-trip suite reads `gray8_1x1`, `gray8_rle`, `rgb8_raw`,
`rgb8_rle` PSD/PSB, `gray16_raw.psb`, `rgb16_rle`, `rgb16_lr16`, `rgba8_rle`,
`resources`, `cmyk8_raw`, `cmyk8_rle`, `cmyk8_zip`, `cmyk16_zip`, `lab8_rle`,
`indexed8_rle`, and the AnimeEffects corpus fixtures, then compares headers,
layer trees, IDs/names/groups/masks, decoded channel bytes, resources, and the
composite. The remaining modes (Bitmap, Duotone, Multichannel, 32-bit Lab) are
covered byte-exactly by `tests/test_writer_breadth.cpp` instead, because their
read side intentionally emits an informational diagnostic that the
"no diagnostics" round-trip fixture loop asserts against.
Unsupportable fixtures are asserted to fail with an explicit code and no output
bytes. `tests/test_writer_breadth.cpp` adds byte-exact 32-bit, CMYK/Lab,
Indexed/Duotone/Multichannel/Bitmap, ZIP, and depth-conversion round-trips.
Authoring-time validation also opened every supported round-trip output, plus
8<->16-bit PSD/PSB conversions, with psd-tools 1.26.0; layer trees, layer
pixels, composite planes, and preserved resources matched the source fixtures
(only the expected unknown-key warnings were logged). The 0.2.0 encoders were
cross-checked the same way (section 8.5).

### 1.3 ZIP channels

Compression 2 (ZIP) and 3 (ZIP with prediction) decode and encode for layer
channels, layer-mask channels, and the merged composite, in PSD and PSB at 8,
16, and 32 bits. Each layer channel payload is one zlib stream. The prediction
filter is reversed per row:

| Depth | ZIP with prediction filter |
|---|---|
| 8 | Per-byte delta within the row, wrapping at 256. |
| 16 | Delta of big-endian 16-bit samples within the row, wrapping at 65536. |
| 32 | Per-byte delta across a row stored as four de-interleaved byte planes, then re-interleaved into big-endian binary32 samples. |

Photoshop's specification lists both ZIP codes without describing the filter
or how merged-image planes are framed. The implementation follows the layout
that psd-tools, ImageMagick, GIMP, and PhotoshopAPI agree on and validates it
against fixtures generated from known source arrays. At 8 bits Photoshop
itself writes plain ZIP (its 16- and 32-bit layer data uses prediction), but
compression 3 at 8 bits is defined the same per-byte way by the reference
readers, so such a file decodes rather than being rejected.

The merged image data section is read in both framings found in the wild: one
zlib stream covering every plane (what psd-tools writes) and one stream per
plane (what a per-channel compressor emits). The first stream is probed to
tell them apart; prediction is applied over `height * channels` rows, which is
identical for either framing because every plane starts on a row boundary.
Writing always uses the single-stream framing.

1-bit channels define no bit packing for either ZIP code. A Bitmap-mode file
whose channel or composite claims ZIP is reported through
`DiagnosticCode::UnsupportedCompression` and that channel is left undecoded;
the writer rejects the same combination with `UnsupportedFeature`.

Safety and diagnostics:

- The memory budget is charged for the declared decoded size before inflating,
  so a small stream cannot expand past the caller's budget.
- A stream that ends before its zlib trailer fails with
  `ErrorCode::Truncated`; corrupt deflate data or an Adler-32 mismatch fails
  with `ErrorCode::Malformed`; a stream that inflates past the declared channel
  size fails with `Malformed` instead of being truncated. No partial channel
  or composite data is ever returned.
- Bytes after a channel's zlib stream are reported as `TrailingBytes` and do
  not fail the read; a channel is only accepted once its stream inflates to
  exactly the declared size.
- Prediction sums use unsigned arithmetic at the sample width, so wrap-around
  is defined and cannot overflow. The encoder applies the same rule.

ZIP decoding uses zlib when it is available. It is an optional feature, not a
configure-time requirement:

- `PSD_CORE_ENABLE_ZIP=ON` (default) uses the system zlib through
  `find_package(ZLIB)`. The library links it privately, and the installed CMake
  package calls `find_dependency(ZLIB)` for consumers of the static library.
- `PSD_CORE_FETCH_ZLIB=ON` (opt-in) builds a pinned zlib 1.3.1 from source with
  `Z_PREFIX` when the system has none, so the objects live inside psd-core and
  cannot collide with another zlib in the process.
- `PSD_CORE_ENABLE_ZIP=OFF` builds with no zlib dependency at all. Raw and RLE
  channels, and the whole document structure, still read and write. Reading a
  channel, mask, or merged image that is ZIP-compressed then fails with
  `ErrorCode::UnsupportedFeature` and a message naming the option; it never
  returns empty channel data as if the decode had succeeded. Structure-only
  reads (`decodeChannels=false`, `decodeComposite=false`) still succeed.

If zlib is missing and neither option is set, configure warns and disables ZIP
rather than failing. The resolved state is recorded in the
`PSD_CORE_ZIP_ENABLED` cache variable and in the installed package config.

ZIP **writing** is implemented for 8/16/32-bit channels and composites when
the build has zlib. Without zlib a ZIP-selected channel fails with
`UnsupportedFeature`; the writer never silently changes the requested
compression. A caller can re-encode by selecting raw or RLE (section 1.2).
That failure is a compile-time branch (`PSD_CORE_HAS_ZIP`), not a runtime
check, and `tools/test-nozip.sh` is the gate that keeps it honest: it
configures, builds, links and runs the whole suite with ZIP off, and fails
unless the ZIP-off cases are the ones that ran.

Fixtures in `tests/fixtures/` cover 8/16/32-bit PSD and PSB ZIP and
ZIP-with-prediction layers, a ZIP layer mask, a four-channel merged composite,
a ZIP-prediction composite, single-stream and per-plane composite framing, and
each failure path. `tests/fixtures/zip_sources.txt` records an FNV-1a hash of
every source channel in native sample order; `tests/test_zip.cpp` compares
every decoded channel against it and spot-checks row samples whose prediction
delta wraps at the sample width. `tests/test_writer_breadth.cpp` re-encodes
the ZIP fixtures through the writer and compares every channel byte.

Development validation also decoded two Photoshop-authored documents from
PhotoshopAPI's MIT test corpus (`Compression_ZipPrediction_16bit.psd` and
`..._32bit.psd`, whose layer records live in `Lr16`/`Lr32` blocks) and every
one of the 20 layer-channel dumps per file matched psd-tools byte for byte.
Those files are not vendored: the corpus rule keeps third-party PSD content
out of the repository.

### 1.4 Color modes, channel counts, and native samples

The reader and writer accept the eight documented color modes. A mode's stored
sample layout is only defined for the depths below; any other combination is
rejected with `ErrorCode::InvalidHeader` naming both the mode and the depth
instead of decoding with a guessed layout.

| Mode | Depth | Color planes | Merged-plane ids |
|---|---|---|---|
| Bitmap (0) | 1 | 1 | 0, then -1 alpha, then 4, 5, ... |
| Grayscale (1) | 8/16/32 | 1 | 0, then -1 alpha, then 2, 3, ... |
| Indexed (2) | 8 | 1 | 0, then -1 alpha, then 2, 3, ... |
| RGB (3) | 8/16/32 | 3 | 0, 1, 2, -1, then 4, 5, ... |
| CMYK (4) | 8/16/32 | 4 | 0..3, -1, then 5, 6, ... |
| Multichannel (7) | 8/16/32 | every declared channel | 0..N-1; no -1 plane |
| Duotone (8) | 8/16/32 | 1 | 0, then -1 alpha, then 2, 3, ... |
| Lab (9) | 8/16/32 | 3 | 0, 1, 2, -1, then 4, 5, ... |

No sample is color-converted, linearized, normalized, or premultiplied. The
bytes are the file's samples in the file's order:

- **CMYK** is stored ink (cyan, magenta, yellow, black), not RGB.
- **Lab** is stored L/a/b; 32-bit over-range and negative values are preserved
  (the writer clamps only when a conversion is explicitly requested).
- **Indexed** planes are palette indices. `Document::indexedColorTable()`
  decodes the 768-byte color table, which Photoshop stores as three 256-byte
  planes rather than 256 interleaved RGB triples. A short table is a warning,
  not a failure: the index plane still decodes.
- **Duotone** stores one grayscale density plane. The ink and tone-curve bytes
  live in the color mode data section, whose layout the specification leaves
  undocumented; they are preserved verbatim and reported as opaque
  (`DiagnosticCode::UnsupportedColorMode`), never guessed at or dropped.
- **Multichannel** planes are all color/spot planes. The mode has no
  transparency plane, so `Header::colorChannels()` returns the declared
  channel count and `mergedTransparency` is false.
- **Bitmap** stores one bit per sample, MSB first, each row padded to a byte
  boundary. `ChannelData` exposes one byte per sample holding the stored bit
  (0 or 1); the bit is not inverted (Photoshop sets it for inked pixels) and
  the sample is not rescaled to 8 bits. Rows wider than 8 pixels therefore
  exercise the padding on every fixture.

Header validation also rejects a channel count below the mode's color-plane
count. Extra planes keep their plane index as the channel id; for CMYK, Lab,
Indexed, Duotone, and Bitmap a header with more than one extra plane is
reported through an informational diagnostic. RGB and grayscale keep their
pre-0.2.0 silent behavior for extra channels so existing corpus files do not
gain observations.

### 1.5 Sample-depth conversion

Conversion is opt-in and never implicit:

- `WriteOptions::depth = 0` follows `Document::header.depth`.
- A different `depth` without `sampleConversion = Rescale` fails with
  `ErrorCode::UnsupportedFeature` and a message naming both depths and the
  option that would allow it.
- `Rescale` performs one of the defined pairs; every other pair fails with
  `UnsupportedFeature`.

| Pair | Rule |
|---|---|
| 8 -> 16 | `v16 = v8 * 257` (exact; 0 and 255 map to 0 and 65535) |
| 16 -> 8 | `v8 = (v16 + 128) / 257` (nearest, .5 up; equal to `round(v16 * 255 / 65535)`) |
| 32 -> 16 | clamp to [0, 1], then `round(v * 65535)` (.5 up) |
| 32 -> 8 | clamp to [0, 1], then `round(v * 255)` (.5 up) |

Out-of-range 32-bit samples clamp to the endpoints, so an HDR document loses
its over-range when down-converted. Positive infinity maps to the maximum,
negative infinity and NaN to 0. 8 -> 32, 16 -> 32, and any conversion to or
from a 1-bit channel are rejected. The output depth must also remain legal for
the mode, so an Indexed document cannot be written at 16 bits and a Bitmap
document cannot be written at 8. The conversion applies to every layer, mask,
group-section, and composite channel; `tests/test_writer_breadth.cpp` checks
the boundary values and the mask path, and
`writer_converted_depth_rescales_every_channel` recomputes every sample of a
16-bit fixture with the documented formula.

### 1.6 Diagnostics on new paths

- A 32-bit document reports `UnsupportedBitDepth` once, explaining that samples
  are native binary32 and conversion is the caller's decision.
- A 1-bit document reports `UnsupportedBitDepth` once, explaining the 0/1
  expansion and that the bit is not inverted.
- A Multichannel document reports the plane-to-channel mapping once.
- A Duotone document reports that the tone/ink data is opaque.
- Indexed color mode data shorter or longer than 768 bytes is reported; the
  extra bytes and the index plane are preserved.
- A header/depth or header/channel-count mismatch fails with
  `ErrorCode::InvalidHeader` and a message naming the mode, the depth or count,
  and the rule.
- Unknown modes fail with `ErrorCode::UnsupportedFeature` listing the
  documented mode values.
- 1-bit ZIP reports the unsupported packing per affected channel and leaves
  that channel undecoded rather than inventing a layout.

### 1.7 Lazy and streaming channel decode

Eager decode remains the default and its behaviour is unchanged. A caller can
ask `read()` to record channel payload spans without decoding, then decode
individual channels or planes on demand:

```cpp
psd::ReadOptions options;
options.lazyChannels = true;
auto reader = psd::Reader::open("large.psd", options);   // or open(span)
if (!reader.ok()) { /* status */ }
const psd::Document& document = reader.value().document();
const psd::Channel& red = document.layers[0].channels[0];
auto plane = reader.value().decodeChannel(red);          // per-call budget
```

1. Every `Channel` records the absolute `dataOffset` of its stored payload and
   the plane `width`/`height` the reader computed (layer rectangle, mask
   rectangle, group-section rectangle, or canvas). `dataLength` keeps its
   pre-0.2.0 meaning. These fields are filled by every read, eager or lazy;
   `lazyChannels = true` simply leaves `data` null instead of decoding.
   `decodeChannels = false` and `decodeComposite = false` keep their meaning:
   no pixels are decoded at read time, and `decodeComposite = false` still
   leaves `Document::composite` null. Spans are recorded regardless, so even a
   structure-only read can decode one channel later.
2. The free function
   `decodeChannel(std::span<const std::byte> file, const Channel&, std::uint64_t
   budget)` decodes one layer, mask, or group-section channel from the source
   bytes. The `Channel` is self-describing, and PSD v1 versus PSB v2 is read
   from the file header. `read()` keeps its signature. `psd::Reader` (memory or
   path) owns a source snapshot and the structure-only `Document` and exposes
   `decodeChannel`, `decodeLayer`, and `decodeCompositeChannel`; it forces
   `lazyChannels` so a caller cannot accidentally decode everything at open.
3. Ownership: each decode call returns a fresh
   `std::shared_ptr<const ChannelData>` owned by the caller. Nothing is cached
   in the document and the `Channel` is not mutated, so dropping the pointer
   frees the plane and residency is exactly what the caller keeps. The `Reader`
   owns a copy of the source bytes (`open(span)` copies; `open(path)` reads the
   file once), so later on-disk changes are not observed and the caller's
   buffer may be freed. Destroying the `Reader` frees the snapshot and document
   but not data already returned. A `Channel` or `Layer` reference passed back
   to the `Reader` must not outlive it.
4. Accounting: at read time a lazy document charges nothing for pixels. Each
   decode call gets its own budget (the reader's `memoryBudget` by default, or
   the per-call override); the decoded plane plus codec scratch is charged
   before allocation, and exceeding it fails with
   `ErrorCode::MemoryBudgetExceeded` without returning partial data. Planes
   returned by earlier calls are not counted against later calls; the caller
   decides how many stay resident. The source byte snapshot and the document
   structure are not charged, matching the eager path, which never charged its
   input buffer.
5. Per-codec bound: a layer, mask, or group channel is one plane (plus the zlib
   window for ZIP). Raw and RLE merged planes are one plane; an RLE plane
   charges only its own slice of the shared row-count table, not the whole
   table. A ZIP merged image is one deflate stream for all planes, so decoding
   one of its planes inflates the whole composite transiently under that call's
   budget before returning the requested plane. That peak is documented rather
   than hidden and is still bounded. Region/row-range decode
   (`Reader::decodeRegion`) is not offered: RLE counts and the ZIP prediction
   filter are sequential, so a region API would be a false bound.
   `ChannelData::row(y)` remains the row accessor over a decoded plane.
6. Equivalence: the lazy path reuses the same decode helpers as the eager path,
   and `tests/test_reader_pixels.cpp` compares every valid fixture channel and
   merged plane byte-for-byte against an eager read;
   `tests/test_ae_parity.cpp` repeats the AnimeEffects corpus against its
   psd-tools hashes. Payload corruption or truncation is reported by the decode
   call rather than by the structure read, which is what lets `bad_rle.psd` and
   `truncated_composite.psd` read structurally and fail only on the affected
   plane. Measured eager-versus-lazy time and peak RSS are in section 8.7.

## 2. Non-negotiable rules

1. **No Qt, no UI, no app types in the core.** C++20, standard library only.
   Optional Qt adapters belong in consumer repositories.
2. **No app caps or app policy in the parser.** No hard-coded art, layer, or
   memory limits. Callers pass a memory budget and decide whether to skip,
   downscale, rasterize, or reject.
3. **No PNG/package output.** The library exposes channel data; app adapters
   write packages, PNGs, tiles, or project files.
4. **No silent data loss.** Every layer record and additional-info block is
   exposed. Unsupported typed semantics are diagnostics, not silent drops.
5. **No compositing baked into parsing.** Expose clipping, blend mode, group
   blend, opacity, and masks. Optional composition is a separate module.
6. **Lazy/streaming channels.** Large PSDs must not require every decoded layer
   in memory. Channel data is decoded on demand under a caller budget.
7. **One parser and one writer.** Consumers link the same library; adapters may
   not fork parsing logic.
8. **License-clean.** No AnimeEffects GPL code is copied. Reading its behavior
   and using it as a black-box oracle is allowed. `psd_sdk` (BSD-2-Clause) may
   be used as a reference or base, with notices preserved.
9. **No Python at runtime.** Python is allowed only for development validation
   and corpus generation.
10. **Fuzz and corpus gates.** A parser change without a fixture or fuzz
    coverage is incomplete.

## 3. Scope

### 3.1 v1 reader

- PSD and PSB; PSD version 1 and PSB version 2.
- Bitmap (1-bit), grayscale, Indexed, RGB, CMYK, Multichannel, Duotone, and
  Lab, with the mode/depth rules in section 1.4.
- 1, 8, 16, and 32-bit channels. 32-bit float data is exposed as native channel
  data; conversion is an adapter decision.
- Raw, RLE, ZIP, and ZIP-with-prediction channel compression (raw and RLE for
  1-bit data).
- Pixel layers, groups/folders, layer masks, vector masks (structurally), and
  merged composite.
- Layer IDs (`lyid`), Unicode names (`luni`), visibility, opacity, blend mode,
  clipping, fill opacity, flags, section dividers.
- Image resources, ICC profile, resolution, guides, and unknown resource blocks.
- Text, adjustment, and smart-object layers are structurally exposed; their
  descriptors and raw tagged blocks are preserved. Live execution is out of
  scope.

### 3.2 v1 writer

- PSD and PSB; all eight color modes at the depths section 1.4 defines.
- Pixel layers, groups, masks, stable layer IDs, names, visibility, opacity,
  blend modes in the supported set, clipping, and flags.
- Raw, RLE, ZIP, and ZIP-with-prediction channel writing; explicit sample-depth
  conversion (section 1.5).
- Preserve unknown additional-info/resource blocks when round-tripping; report
  blocks that cannot be preserved.
- Write the merged composite from caller-supplied data or an explicit
  compose pass. Never invent a composite silently.
- No app-specific depth, pivots, rig hierarchy, or sidecar fields; those stay in
  consumer sidecars.

### 3.3 Explicit non-goals

- Live text layout/editing.
- Executing smart-object contents or Photoshop layer effects.
- A Photoshop-compatible renderer/compositor.
- App document models, undo, tiles, GPU upload, or UI.
- Python tooling at runtime.

## 4. Model and API shape

The exact API is not frozen; this is the intended shape. The installed headers
(`include/psd/`) are authoritative for 0.2.0; they add `LayerKind::Fill`,
`SectionDivider`, `Layer::serializedIndex`, `Layer::groupSection` (the opening
bounding record of a group), block signatures/data offsets, and `Diagnostics`
accessors beyond the sketch below.

```cpp
namespace psd {

struct Header {
  uint16_t version;       // 1 = PSD, 2 = PSB
  uint16_t channels;
  uint32_t width;
  uint32_t height;
  uint16_t depth;         // 8, 16, 32
  uint16_t colorMode;
};

struct AdditionalInfo {
  std::array<char, 4> key;
  std::vector<std::byte> data;
};

struct ResourceBlock {
  uint16_t id;
  std::string name;            // Pascal/UTF-8 where available
  std::vector<std::byte> data;
};

struct Mask {
  Rect rect;
  uint8_t defaultColor = 0;
  uint8_t flags = 0;
  bool hasReal = false;
  uint8_t realFlags = 0;
  uint8_t realUserBackground = 0;
  Rect realRect;
};

struct Channel {
  int16_t id;
  uint16_t compression;
  uint16_t depth;
  // Decoded lazily under ReadOptions::memoryBudget.
  std::shared_ptr<const ChannelData> data;
};

struct ImageData {
  uint16_t compression;
  bool hasTransparency = false;
  std::vector<Channel> channels;
};

enum class LayerKind {
  Pixel, Group, Text, Adjustment, SmartObject, Unknown
};

struct Layer {
  int32_t psdId = -1;          // lyid when present
  std::string name;            // UTF-8
  std::string unicodeName;     // luni when present
  Rect rect;
  LayerKind kind = LayerKind::Unknown;
  std::vector<Channel> channels;
  std::optional<Mask> mask;
  std::array<char, 4> blendMode; // 8BIM fourcc
  uint8_t opacity = 255;
  uint8_t fillOpacity = 255;
  uint8_t clipping = 0;
  uint8_t flags = 0;
  std::vector<AdditionalInfo> additionalInfo;
  std::vector<Layer> children;  // groups; empty for leaves
};

struct Document {
  Header header;
  std::vector<ResourceBlock> imageResources;
  std::vector<Layer> layers;    // document tree order
  std::shared_ptr<const ImageData> composite; // merged image, optional
  std::vector<AdditionalInfo> globalAdditionalInfo;
  std::vector<std::byte> colorModeData;
  Diagnostics diagnostics;
};

struct ReadOptions {
  size_t memoryBudget = 0;      // 0 = library default, not an app cap
  bool decodeChannels = true;
  bool decodeComposite = true;
};

struct WriteOptions {
  uint16_t depth = 0;           // 0 = document depth; no requantization
  uint16_t version = 1;         // 1 = PSD, 2 = PSB
  bool preserveUnknown = true;
  bool writeComposite = true;
};

enum class InterleavedFormat { Gray8, Gray16, RGB8, RGB16, RGBA8, RGBA16 };

struct Image {
  uint32_t width = 0;
  uint32_t height = 0;
  InterleavedFormat format = InterleavedFormat::RGBA8;
  std::vector<std::byte> pixels;
};

Result<Document> read(std::span<const std::byte> bytes, const ReadOptions&);
Result<Document> read(const std::filesystem::path&, const ReadOptions&);
Result<void> write(const Document&, const WriteOptions&, std::ostream&,
                   Diagnostics* = nullptr);
Result<void> write(const Document&, const WriteOptions&,
                   const std::filesystem::path&, Diagnostics* = nullptr);

} // namespace psd
```

Rules for the model:

- Layer rects use PSD canvas coordinates; adapters convert.
- Channels are planar and keep their native bit depth. The library never forces
  RGBA8 or premultiplied alpha.
- `Layer::children` represents group structure; the flat serialized layer order
  remains available for round-trip.
- `psdId` is the stable match key. Empty/absent IDs are reported, not invented.
- `additionalInfo` preserves unknown keys byte-for-byte for round-trip.
- `Diagnostics` carries severity, code, message, byte offset, and layer path.
- Errors never throw across the public API; use `Result<T>`.

Optional `compose` module:

```cpp
namespace psd::compose {
struct Options {
  bool bakeClipping = false;
  bool applyGroupBlend = false;
  bool rasterizeUnsupported = false;
  uint16_t outputDepth = 0;     // 0 = native
};
Result<Image> flatten(const Document&, const Options&);
}
```

`flatten()` is for consumers that need a preview or app package. The reader
does not apply these options implicitly.

## 5. Architecture

```text
psd-cores/
  include/psd/            public model, reader, writer, diagnostics
  src/model/              document/layer/channel types, diagnostics
  src/reader/             header, resources, layer records, channels, composite
  src/writer/             PSD/PSB serialization, block preservation
  src/codecs/             raw, RLE, ZIP, ZIP-prediction (optional zlib)
  tests/                  unit, round-trip, corpus, fuzz regressions
  fuzz/                   reader/writer targets
  examples/consumer/      clean-consumer proof (source, FetchContent, package)
  tools/                  fixture generator, validate tool, consumer test
  cmake/                  package config
  docs/                   migration and release documentation
  PROJECT.md README.md CHANGELOG.md
```

- Static library by default; no ABI promise across compilers. A shared build
  (`BUILD_SHARED_LIBS=ON`) sets `VERSION`/`SOVERSION` (0.2.0 / 0) and is for
  packagers.
- Source consumption: `add_subdirectory(third_party/psd-core EXCLUDE_FROM_ALL)`
  or `FetchContent`, then `psd-core::psd-core`; no install step. Embedded
  builds default tests/tools/install rules off and never modify the parent's
  compiler launcher, warning policy, or test tree.
- Installed package: `find_package(psd-core CONFIG REQUIRED)` and
  `target_link_libraries(app PRIVATE psd-core::psd-core)`.
- `tools/test-consumer.sh` builds a real consumer through all three paths in a
  temporary directory with `CMAKE_PREFIX_PATH` empty and no installed
  psd-core, including no-zlib and shared variants.
- Public headers are C++20 and have no Qt includes.
- Reader owns bounds checks; no pointer arithmetic escapes the parser.
- Writer uses a two-pass or seekable stream for section lengths; PSB lengths are
  checked for overflow.

## 6. Versioning and consumption

Repository: `~/dev/psd-cores`.

- **SemVer.** `0.x` while the API is unstable; `1.0` when reader, writer, and
  corpus are stable.
- **Major** for API or observable behavior breaks, **minor** for features,
  **patch** for fixes/security.
- Apps pin an exact tag/commit. They do not track `main`.
- No lockstep: Mica, Sunder, and AnimeEffects may use different versions.
- Static linking avoids cross-app ABI problems. If a shared build is ever
  shipped, add `SOVERSION` and a compatibility policy.
- The library owns parser/writer/corpus/fuzz CI. Each app owns its adapter and
  integration tests against its pinned version.
- Release note includes migrations and parser behavior changes.

### 6.1 0.2.0 changes for consumers

Everything is additive except the two behavior changes called out below.

- `WriteOptions::sampleConversion` (`None` by default). A caller that previously
  relied on `WriteOptions::depth` with a different depth failing can now opt in;
  the default failure mode and its `UnsupportedFeature` code are unchanged.
- `Header::colorChannels()` returns the declared channel count for
  Multichannel (RGB/Lab were already 3 and CMYK 4). Code that assumed every
  non-RGB mode had one color plane gets the correct Multichannel count.
- **Behavior:** a group's `Layer::rect` is now the closing record's rectangle
  (the record `serializedIndex` points at); `Layer::groupSection->rect` is the
  opening bounding record. Both records now round-trip. Previously the closing
  rectangle was discarded and the opening rectangle was used for both.
- **Behavior:** documents that used to fail with `UnsupportedFeature` (32-bit,
  CMYK, Lab, Indexed, Duotone, Multichannel, Bitmap, ZIP writing) now read or
  write. A consumer that used that error as a capability probe should check the
  new documented failure list in section 8.4 instead.
- New API: `isKnownColorMode`, `colorModeAllowsDepth`, `compositeChannelIds`,
  `Document::indexedColorTable`, `Mask::real*` flag accessors.
- New development tool: `psd-core-bench` (not installed).
- Static linking avoids cross-app ABI problems. A shared build is supported for
  packagers with `SOVERSION` (section 5).
- The library owns parser/writer/corpus/fuzz/consumer CI. Each app owns its
  adapter and integration tests against its pinned version.
- Release note includes migrations and parser behavior changes. The release
  procedure is `docs/releasing.md`.
- Security fixes are released as patches; consumers update when they can.
- ZIP is optional (`PSD_CORE_ENABLE_ZIP`), so a consumer without zlib builds the
  library with no third-party dependency (section 1.3).

Consumption pattern:

```text
psd-core ──► Mica adapter         ──► Mica package / PSD writer
         ├─► Sunder adapter       ──► 16-bit tiles / sidecar merge
         └─► AnimeEffects adapter ──► project nodes / PSD writer
```

Adapters may not add a second parser. App-specific caps, flattening, and
sidecars stay in the app.

## 7. Consumer responsibilities

### Sunder

- Map `psd::Document` to tiled 16-bit document layers.
- Own round-trip sidecar, stable ID merge, conflicts, and orphan policy.
- Own 8-bit/16-bit export policy and PSD writer configuration.
- Use `psd_sdk` only as a transitional parser/oracle until `psd-core` passes the
  combined corpus; then remove it from the runtime.

### Mica

- Map pixel layers/masks/groups to its 3D layer model; keep depth/pivots in
  Mica's own sidecar.
- Keep the current 8-bit package adapter as a consumer option, not a library
  limitation.
- Use the shared writer for PSD/PSB export; do not maintain a second writer.
- Depth fields, sculpt data, and 3D camera state are never written as PSD
  layer data.

### AnimeEffects

- Map the neutral model to its resource/project nodes.
- Remain GPLv3; a permissively licensed library can be consumed by a GPLv3
  application.
- Use its existing writer behavior as a conformance reference, not as code to
  copy.

## 8. Testing and corpus

- Fixtures generated with psd-tools (dev-only), Photoshop versions named in each
  consumer's compatibility matrix, CC0/public-domain PSDs, and synthetic edge
  cases.
- Test framework: **Catch2 v3**, a test-only `PRIVATE` dependency that consumers
  never see (`tests/CMakeLists.txt` requires the CMake package and says so when
  it is missing; `-DPSD_CORE_BUILD_TESTS=OFF` avoids it entirely). Every
  `TEST_CASE` is its own ctest entry, labelled `unit`, `fuzz`, or `parity`, with
  a per-case `TIMEOUT` at 2x the group's budget, so `ctest -R`, `-L`, `-j`, and
  per-case JUnit output all work. `tests/fixture_util.h` and
  `tests/writer_support.h` are the shared helpers; there is no hand-rolled
  assert/main harness.
- Coverage: PSD/PSB; Bitmap/grayscale/Indexed/RGB/CMYK/Multichannel/Duotone/Lab;
  1/8/16/32-bit read and write; layers/groups/masks/IDs; clipping; group blend;
  unknown blocks; raw/RLE/ZIP/ZIP-with-prediction channels; sample-depth
  conversion; malformed/truncated files; oversized dimensions; writer
  round-trips. The same suite runs with `PSD_CORE_ENABLE_ZIP=OFF`, where ZIP
  fixtures assert `ErrorCode::UnsupportedFeature` instead of decoded samples
  and the writer asserts the same code for a ZIP-selected channel;
  `tools/test-nozip.sh` is the CI gate for that configuration (it fails unless
  the ZIP-off cases are in the suite and the ZIP-enabled ones are not).
- Source-consumption acceptance: `tools/test-consumer.sh` builds
  `examples/consumer` in a temporary directory through a vendored snapshot
  (`add_subdirectory`), `FetchContent`, and `find_package` against a temporary
  install prefix, with `CMAKE_PREFIX_PATH` empty and no installed psd-core,
  plus no-zlib and shared variants. CI runs it on every Release job.
- Cross-app tests: each adapter imports the same fixture and reports structure;
  the library does not compare app renderings.
- Black-box comparison with AnimeEffects and Mica on their fixtures validates
  parity without copying their code.
- Fuzz targets for reader and writer; no crashes, hangs, OOM, or out-of-bounds.
- Performance: bounded memory, streaming channels, no full-document copies.
- Corpus licensing: do not vendor research-only or unclear-license PSDs; use
  generated fixtures where possible.
- Ground truth: every generated fixture's stored samples are recorded as FNV-1a
  hashes written from the source arrays and independently checked against
  psd-tools' decode at generation time (section 8.2).

### 8.1 Fuzzing and 0.1.0-0.2.0 hardening

`fuzz/` contains libFuzzer targets; the normal test build does not link the
fuzzer runtime (the CMake option is off by default and requires Clang):

- `psd-fuzz-reader` parses arbitrary bytes three ways: full decode with a
  64 MiB budget, structure-only (`decodeChannels`/`decodeComposite` off), and a
  4 KiB budget. Every successful full parse is written back and re-read. The
  target asserts that layer depth stays within `kMaxLayerDepth`, writer output
  parses, the write/read model digest (headers, resources, unknown blocks,
  layers, masks, channel bytes, composite) is unchanged, and a documented
  implicit depth change emits no output.
- `psd-fuzz-writer` uses documents accepted by the reader and exercises the
  option matrix: same-format round-trip with preserved unknowns and the
  composite, the opposite PSD/PSB container with unknowns dropped and no
  composite, plus an implicit depth change that must be rejected. Successful output must parse and
  preserve the digest; failed writes must leave the stream empty.
- `fuzz/generate_seeds.py` adds deterministic deep-nesting and extreme-rectangle
  seeds that byte mutation rarely produces. `fuzz/psd.dict` carries PSD/PSB
  structural tokens. `fuzz/run_campaign.sh` builds through heavygate and runs
  both targets over `tests/fixtures` plus the generated seeds.

Build and run:

```sh
cmake -S . -B build-fuzz -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DPSD_CORE_BUILD_TESTS=OFF -DPSD_CORE_BUILD_TOOLS=OFF \
    -DPSD_CORE_BUILD_FUZZERS=ON \
    -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++

# The campaign configures, builds, and runs both targets in one gated job.
# MEMGATE_NO_ULIMIT=1 gives ASan its virtual shadow mapping; the scope still
# caps resident memory. 180 s per target is the default below:
PSD_FUZZ_SECONDS=180 MEMGATE_NO_ULIMIT=1 heavygate --profile -- fuzz/run_campaign.sh
```

The campaign script builds directly when it already runs under heavygate and
uses the build lane otherwise; a nested `heavygate --build --` inside a gated
job would wait for that job's own exclusive marker.

The 0.1.0 bounded campaign used 120-180 s per target with `-timeout=10`,
`-max_len=262144`, the fixture corpus plus generated seeds, and mutations. It
executed 135,614 reader and 239,463 writer units in the final clean runs (2,465
and 2,533 libFuzzer edge counters, 10,418 and 11,523 features) with no crashes,
hangs, sanitizer reports, or OOM. A fresh-seed repeat at 120 s executed
125,208 reader and 173,836 writer units (2,457 and 2,508 edge counters). This
container reports a cgroup-inflated RSS to sanitizer_common, so campaigns use
`-rss_limit_mb=0` plus
`-malloc_limit_mb=512`; on a normal host set `PSD_FUZZ_RSS_LIMIT_MB=2048`.
ASan/UBSan are enabled with `-fno-sanitize-recover=all`. ASan reserves a very
large virtual shadow region, so the campaign process runs with
`MEMGATE_NO_ULIMIT=1` as memgate documents; the systemd scope still caps
resident memory.

The ZIP slice's campaign ran 60 s per target over the 49-file corpus (the
0.1.0 fixtures plus every ZIP fixture and the generated 8-bit ZIP,
ZIP-prediction, and 64x64 short-stream seeds). The reader executed 84,240
units (peak RSS 138 MiB) and the writer 136,543 units (peak RSS 200 MiB), with
no artifacts, crashes, hangs, or sanitizer reports.

Failures found and fixed in this slice:

- RGB documents with extra (alpha) channels and a zero-length layer-and-mask
  section reported `mergedTransparency=false`, so write/read changed the model.
  The flag is now derived from the header before the optional layer section.
- A non-group record inside the deepest allowed group was attached at
  `kMaxLayerDepth + 1`. Reader flattening now caps both group and leaf records.
- `Rect::width()/height()` used int32 subtraction; a record with INT32_MIN/MAX
  corners was signed-overflow UB before validation. The accessors now compute
  in int64 and saturate, so the parser rejects the rectangle.
- Diagnostics were unbounded: a host file could attach one observation per
  block and copy a long layer name into each. `Diagnostics` now retains at most
  4096 items, truncates messages to 1 KiB and layer paths to 512 bytes, and
  reports the dropped count through `suppressed()`.
- The writer stores error paths per serialized record; those are capped to 512
  bytes so a deep tree cannot multiply untrusted names without bound.
- `kMaxLayerDepth` (128) is now a public model constant. The reader flattens
  deeper groups/records with `LayerStructureRepaired`; the writer rejects a
  programmatic model deeper than the limit with `UnsupportedFeature`.

Regression coverage lives in `tests/test_fuzz_regressions.cpp` (deep nesting,
depth-limit leaves, extreme rectangles, writer depth parity, alpha without a
layer section), `tests/test_model.cpp` (diagnostics bounds), and a 341-byte
reader artifact in `tests/fixtures/fuzz/` with its own SHA-256 manifest.

### 8.2 Fixture ground truth

`tools/generate_fixtures.py` records two independent source tables:

- `tests/fixtures/zip_sources.txt` for the ZIP fixtures (section 1.3).
- `tests/fixtures/mode_sources.txt` for every mode/depth/compression fixture:
  `cmyk8_raw`, `cmyk8_rle`, `cmyk8_zip`, `cmyk16_zip`, `lab8_rle`, `lab32_raw`,
  `indexed8_rle`, `duotone8_raw`, `multichannel8_raw`, `multichannel16_rle`,
  `bitmap1_raw`, and `bitmap1_rle`.

Each row records the owner (layer or composite), file, layer name, channel id,
dimensions, depth, and the FNV-1a hash of the samples psd-core exposes. The
generator writes the hash from the source array and first checks psd-tools'
independent decode of the same plane against it, so a passing C++ comparison
means both implementations agree with the authored image, not merely with each
other. `tests/test_color_modes.cpp` walks every recorded channel and compares
the bytes, dimensions, and depth. It also checks the mode semantics that a
hash cannot express: the Indexed palette accessor, Duotone data preservation,
Multichannel plane ids and the absent alpha plane, 1-bit expansion and row
padding, over-range 32-bit Lab samples, and the diagnostics for ambiguous
data.

Malformed fixtures cover a short Indexed palette, a bad Duotone tone payload,
Bitmap/Indexed/Multichannel depth mismatches, a CMYK channel count below four,
an unknown color mode, a 1-bit channel claiming ZIP, a 32-bit color-mode-data
length past the end of the file, and a PSB layer-channel length past the end of
its section.

### 8.3 AnimeEffects differential corpus and read report

AnimeEffects imports only PSD v1, RGB, 8-bit, raw/RLE, layered, flattened, or
masked documents. `tools/generate_fixtures.py` records psd-tools' decode of the
six fixtures that match that shape (`rgb8_raw`, `rgb8_rle`, `resources`,
`ae_flattened_rgb8_raw`, `ae_flattened_rgb8_rle`, `ae_masked_rgb8_rle`) in
`tests/fixtures/ae_corpus.txt`: header, layer order and parents, names, ids,
rectangles, opacity, fill opacity, blend fourcc, clipping, flags, mask
rectangles/defaults/flags, the real-mask rectangle and flags, and the FNV-1a
hash of every layer, mask, and composite channel.

`tests/test_ae_parity.cpp` compares all of it and additionally requires zero
reader diagnostics on these valid files. A group is modeled as one layer built
from its closing record with the opening bounding record in `groupSection`, so
both records' rectangles and blocks round-trip and the group rectangle is
compared like any other layer field.

Corpus validation and the read report use the development tools (built by
`PSD_CORE_BUILD_TOOLS`, on by default at top level):

```sh
heavygate --build --tree build -- cmake --build build -j8
build/psd-core-validate --budget-mb 4096 --roundtrip <dir-or-file>...
build/psd-core-bench --corpus tests/fixtures/ae_corpus.txt     --fixture-dir tests/fixtures --iterations 200
```

At 0.1.0 all 36 PSD/PSB files in the Sunder/Mica/AnimeEffects/see-through
checkouts read successfully with a 4 GiB budget, and all 36 reproduced the same
model digest after a writer round-trip (0 unsupported, 0 mismatches).
`psd-core-bench` prints per-file minimum/median/mean read time, decoded channel
bytes, and the process peak RSS; it is a report, not a ctest gate, and makes no
timing assertions. The 0.2.0 measurements are recorded in section 8.5.

### 8.4 Known unsupported paths

| Path | Reader | Writer |
|---|---|---|
| Lazy/streaming channel decode | Implemented for layer, mask, group, and merged channels (section 1.7); a ZIP merged image inflates the whole stream transiently to return one plane | n/a |
| Region/row-range decode | Not offered; `ChannelData::row(y)` reads rows of a decoded plane | n/a |
| Group nesting > `kMaxLayerDepth` | Flattened at the enclosing level with `LayerStructureRepaired` | `UnsupportedFeature`; flatten the model |
| Vector/user mask parameters | Preserved as raw mask `extra` bytes with `UnsupportedMaskParameters` | Preserved verbatim |
| Missing composite | Null composite, `MissingComposite` diagnostic | `NotImplemented` unless `writeComposite=false` |
| Duotone ink/tone curve | Preserved verbatim; not interpreted (undocumented layout) | Preserved verbatim |
| Indexed palette shorter than 768 bytes | Warning; index plane still decodes | `Malformed` (a valid Indexed file needs its table) |
| 1-bit ZIP channels | `UnsupportedCompression` diagnostic; channel undecoded | `UnsupportedFeature` |
| 8->32, 16->32, or any 1-bit conversion | n/a | `UnsupportedFeature` |
| Writer memory | n/a; channels decode under the caller budget | Complete file buffered in memory before the destination is touched; no writer budget option yet |
| Diagnostics overflow | Retained items capped; `suppressed()` reports the rest | Same cap in writer diagnostics |

### 8.5 Read-time and memory report (0.2.0)

Command (2000 in-memory parses per file, Clang RelWithDebInfo, this host):

```sh
build/psd-core-bench --corpus tests/fixtures/ae_corpus.txt \
    --fixture-dir tests/fixtures --iterations 2000
```

| file | bytes | decoded | layers | min ms | median ms | mean ms |
|---|---|---|---|---|---|---|
| ae_flattened_rgb8_raw.psd | 138 | 90 | 0 | 0.008 | 0.009 | 0.023 |
| ae_flattened_rgb8_rle.psd | 183 | 90 | 0 | 0.017 | 0.018 | 0.020 |
| ae_masked_rgb8_rle.psd | 622 | 228 | 2 | 0.066 | 0.067 | 0.078 |
| resources.psd | 580 | 84 | 1 | 0.048 | 0.049 | 0.056 |
| rgb8_raw.psd | 523 | 245 | 1 | 0.027 | 0.028 | 0.033 |
| rgb8_rle.psd | 1718 | 471 | 4 | 0.161 | 0.165 | 0.186 |

Summary: 6 files, 3,764 input bytes, 1,208 decoded channel bytes, 0.395 ms
mean total per corpus pass, peak RSS 7.7 MiB (`ru_maxrss`, which includes the
test process and never drops; the before-read value was also 7.7 MiB).
Structure-only (`decodeChannels`/`decodeComposite` off) is 0.203 ms mean total.
Medians on this host vary by roughly 10% between runs; the numbers are a
report, not a threshold.

AnimeEffects' own reader was not measured: its `PSDReader` depends on Qt and
the AnimeEffects image types, and the tree is read-only GPLv3, so a throwaway
harness outside the tree would have required copying GPL code. The migration
budget is instead stated as: parsing the whole AE-importable corpus stays well
under one millisecond on this host and peak RSS does not rise above the process
baseline. Both hold with three orders of magnitude of headroom. AnimeEffects
also converts to `QImage`, which psd-core deliberately does not do, so a
parse-only comparison would not be like-for-like even if it were available.

The numbers are a report, not a gate: `psd-core-bench` is a development tool
and no ctest case asserts a timing threshold.

Authoring-time encoder cross-check (psd-tools 1.26.0, a separate implementation):
a document read from each of `zip8_rgb`, `zip16_rgb`, `zip32_rgb`,
`cmyk8_zip`, `cmyk16_zip`, `lab32_raw`, `bitmap1_rle`, `indexed8_rle`, and
`ae_masked_rgb8_rle` was written back with the writer, and psd-tools decoded the
output: header, color-mode data, every composite plane, and every layer and mask
channel were byte-identical to its decode of the input. A 16->8 conversion of
`rgb16_rle` written by the writer matched `(v16 + 128) / 257` for every
composite plane and layer channel when psd-tools decoded it. This checks the
ZIP and prediction *encoders* against an independent decoder rather than only
against psd-core's own decoder.


### 8.6 Fuzz campaign (0.2.0)

The 0.2.0 campaign rebuilt both targets with ASan/UBSan and ran 60 s per target
over the fixture corpus plus generated seeds (`-timeout=10 -max_len=262144
-rss_limit_mb=0 -malloc_limit_mb=512`). The copied corpus contained 1,108
reader and 1,164 writer files after earlier runs' added units:

- reader: 94,497 executed units, peak RSS 218 MiB, 0 artifacts.
- writer: 134,171 executed units, peak RSS 407 MiB, 0 artifacts.

No crashes, hangs, sanitizer reports, or OOM. Because every mode fixture is
copied into the corpus, the campaign also exercises the new paths: a parsed
Bitmap/CMYK/Lab/Indexed/Duotone/Multichannel document is written back and
re-read, and an implicit depth change must still fail without output.


### 8.7 Lazy decode report (0.2.0)

`psd-core-bench` runs the same decoding workload two ways. Eager calls
`psd::read()` and decodes everything. Lazy calls `psd::Reader::open()` and then
decodes every layer, mask, group-section, and merged channel one at a time,
dropping each result; both report the same `decoded` byte total, so the times
are comparable. Each row below is a fresh process, because `ru_maxrss` never
drops within a process.

Largest existing fixture (`tests/fixtures/rgb8_rle.psb`, 1,890 bytes, 354
decoded channel bytes, 4 layers), 5,000 in-memory iterations:

```sh
build/psd-core-bench --iterations 5000 tests/fixtures/rgb8_rle.psb
build/psd-core-bench --lazy --iterations 5000 tests/fixtures/rgb8_rle.psb
build/psd-core-bench --structure-only --iterations 5000 tests/fixtures/rgb8_rle.psb
```

| mode | min ms | median ms | mean ms | peak RSS |
|---|---|---|---|---|
| eager | 0.015 | 0.016 | 0.021 | 7,956 KiB |
| lazy, all channels | 0.019 | 0.020 | 0.025 | 7,804 KiB |
| structure only | 0.011 | 0.011 | 0.011 | 7,832 KiB |

At this size the process baseline is about 7.8 MiB, so there is no measurable
residency difference; lazy pays a small per-call overhead. The fixture corpus
is deliberately tiny, so a generated document is used for the residency claim:

```sh
build/psd-core-bench --make-synthetic /tmp/psd-core-bench-large.psd \
    --layers 24 --size 1024 --compression 1
# wrote 9,987,016 bytes / 78,643,200 decoded bytes
build/psd-core-bench --iterations 31 /tmp/psd-core-bench-large.psd
build/psd-core-bench --lazy --iterations 31 /tmp/psd-core-bench-large.psd
build/psd-core-bench --structure-only --iterations 11 /tmp/psd-core-bench-large.psd
```

| mode | iterations | min ms | median ms | mean ms | peak RSS |
|---|---|---|---|---|---|
| eager | 31 | 39.708 | 40.814 | 42.704 | 92,116 KiB |
| lazy, all channels | 31 | 39.971 | 43.674 | 44.479 | 25,012 KiB |
| structure only | 11 | 0.037 | 0.038 | 0.046 | 23,796 KiB |

The lazy peak is the bench's 9.5 MiB input buffer, the Reader's own snapshot of
it, and one decoded 1 MiB plane; the eager peak holds all 75 MiB of decoded
planes. Decoding every channel on demand is about 7% slower than the eager
bulk path, as expected from per-call setup. Time to structure is three orders
of magnitude lower (0.038 ms versus 40.8 ms), and a caller that keeps one plane
instead of all of them stays near the file size rather than the decoded size.
These numbers are a report, not a ctest gate. The bench ran through `heavygate`
(`--tree build`) on this host; medians move with host load.

## 9. Licensing

**Decision:** BSD-2-Clause. It is GPLv3-compatible and permissive enough for
proprietary consumers. `LICENSE` contains the text; every source file carries
an `SPDX-License-Identifier: BSD-2-Clause` header. The owner may revisit this
decision before 1.0.

- `psd-cores` source is original or contributed by copyright holders who can
  license it under the chosen permissive terms.
- No AnimeEffects GPL code is copied; its behavior is used as a black-box reference,
  with provenance review before any code contribution from that project.
- `psd_sdk` (BSD-2-Clause) may be used as a reference/base with notices.
- Mica's own license stays separate; it is currently all-rights-reserved. It may
  consume the permissive library.
- Sunder remains proprietary unless it chooses otherwise; it may consume the
  permissive library with notices.
- AnimeEffects remains GPLv3 and may consume the permissive library.
- `LICENSE` and SPDX headers are present.
- No legal advice; confirm provenance and compatibility before distribution.
- Fixtures are synthetic, generated by `tools/generate_fixtures.py`; they carry
  no third-party PSD content.

## 10. Milestones

### P0 — Skeleton and corpus — **complete**

- Repository, CMake package skeleton, public headers, diagnostics, test harness.
- License decision and `LICENSE` file (BSD-2-Clause).
- Corpus generator and fixture manifest.
- **Exit:** a consumer builds from an installed package and from source
  (vendored snapshot and `FetchContent`) with no install step; the source path
  is the CI-tested default (`tools/test-consumer.sh`).

### P1 — Reader — **complete**

- Header, resources, layer records, groups, masks, IDs.
- Raw/RLE/ZIP/ZIP-prediction channels; 1/8/16/32-bit; all eight color modes;
  PSD/PSB; `Lr16`/`Lr32`.
- Eager decode under a caller memory budget; `decodeChannels` and
  `decodeComposite` opt-outs; lazy per-channel decode with byte-identical
  results (section 1.7).
- **Exit:** corpus fixtures parse; malformed/truncated inputs fail with
  diagnostics; ASan/UBSan clean on the test suite; structure and channel bytes
  cross-checked against psd-tools on the generated corpus and 59 real consumer
  PSDs; every mode/depth/compression path has a recorded sample hash.

### P2 — Writer and round-trip — **complete**

- PSD/PSB writer for raster layers/groups/masks/IDs in all eight color modes at
  their legal depths.
- Raw, RLE, ZIP, and ZIP-with-prediction channel writing; explicit
  sample-depth conversion.
- Preserve unknown blocks; report what cannot be preserved.
- Round-trip structure and pixels; no silent loss.
- **Exit:** combined corpus imports and re-exports; consumer round-trip
  fixtures pass.

### P3 — Adapters and migration

- Mica adapter (package + writer), Sunder adapter (tiles + sidecar),
  AnimeEffects adapter (project nodes).
- Keep transitional parsers until each adapter passes; remove duplicate runtime
  paths one at a time.
- **Exit:** no app runs three parsers; each app has a pinned library version and
  its own integration tests.

### P4 — Breadth and hardening — **complete**

- 32-bit, CMYK/Lab/Indexed/Duotone/Multichannel/1-bit read and write,
  text/smart-object/adjustment structural exposure, PSB writer breadth, ZIP
  writing, explicit depth conversion, lazy/streaming channels.
- AnimeEffects differential corpus, read-time/memory report, fuzz and security
  hardening.
- **Remaining:** the `compose` module, which is still an optional sketch rather
  than an implementation.
- **Exit:** 1.0 criteria: one core, one writer, no app caps in core, combined
  corpus/fuzz clean, license/provenance complete.

## 11. Risks and decisions

| Risk | Mitigation |
|---|---|
| GPL contamination from AnimeEffects | Read behavior only; no code copy; provenance review; permissive base |
| Mica has no license | Add explicit Mica license; library contributions get their own permissive terms |
| Writer round-trip loses unknown data | Preserve raw blocks; diagnostics; corpus round-trip tests |
| Text/smart-object/adjustment scope balloons | Expose structurally; no live execution; composition optional |
| Three consumers force API churn | Neutral model; SemVer; adapters; no app policy in core |
| Large PSD memory blowup | Lazy channels; caller memory budget; streaming tests |
| Corpus license/provenance | Generated/CC0 fixtures; separate corpus repo if needed |
| `psd_sdk` is insufficient | Use as BSD reference/base; replace internally without changing API |
| Mica/Sunder/AnimeEffects differ on layer semantics | Adapter tests; shared structural corpus; app-specific policy outside core |
| System zlib is a new runtime dependency | Optional (`PSD_CORE_ENABLE_ZIP`); a no-zlib build keeps raw/RLE and fails ZIP reads with `UnsupportedFeature`. When enabled, one widely available library is linked privately; the package config exports `find_dependency(ZLIB)` only for a system-zlib build; the memory budget bounds inflate output. |

## 12. Open decisions

1. ~~Library license: Apache-2.0 vs BSD-2-Clause.~~ Resolved: BSD-2-Clause.
2. ~~CMake package name finalization.~~ Resolved: repository `psd-cores`,
   package `psd-core`, target `psd-core::psd-core`.
3. Whether `psd_sdk` is a base or only a reference (0.1.0 contains no copied
   `psd_sdk` code; psd-tools is used only as an authoring-time oracle).
4. Writer compression defaults and whether ZIP write is v1.
5. Corpus location: `tests/fixtures` vs separate `psd-cores-corpus`.
6. Minimum Photoshop versions for writer compatibility.
7. Whether a C ABI is ever needed; C++ static is the default.
