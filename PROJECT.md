# psd-cores — shared PSD reader/writer

**Status:** P0 complete; P1 reader slice and P2 writer implemented (0.1.0).  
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

## 1.1 Implementation status (0.1.0)

| Area | 0.1.0 |
|---|---|
| PSD v1 / PSB v2 headers | Read; version, channels, dimensions, depth, mode |
| RGB and grayscale | Read |
| 8, 16, 32-bit channels | Read; 32-bit floats are native big-endian binary32 |
| Raw, RLE, ZIP, and ZIP-with-prediction channels | Read for layer, mask, and merged-image channels at 8, 16, and 32 bits; ZIP is an optional build feature (section 1.3) |
| Bitmap depth 1, CMYK, Lab, Indexed, Duotone, Multichannel reader | Explicit `UnsupportedFeature` failure (post-0.1) |
| Layer records | Rects, blend mode, opacity, fill opacity, clipping, flags, IDs (`lyid`), names (`luni`), section dividers, groups |
| Layer masks | `-2` and `-3` rects/flags; mask parameters preserved as raw bytes |
| Unknown additional-info/resource blocks | Preserved byte-for-byte with diagnostics where interpretation is skipped |
| Image resources, ICC (1039), resolution (1005) | Read; all blocks exposed |
| Merged composite | Read for raw, RLE, ZIP, and ZIP-with-prediction 8/16/32-bit; written from caller-supplied data |
| Writer | PSD/PSB RGB and grayscale, 8/16-bit, pixel layers, groups, masks, IDs/names, blend/opacity/fill/clipping/flags, raw and RLE channels; 32-bit, CMYK/Lab, ZIP writing, and sample-depth conversion fail explicitly |
| Writer unknown blocks | Resources, global additional-info, layer additional-info, blending ranges, and mask extras preserved; dropped blocks reported when `preserveUnknown` is false |
| Writer destination safety | Full validation/encoding in memory; path writes use a same-directory temporary and rename, so failures leave the destination untouched |
| Memory budget | Eager bounded decode; `ReadOptions::memoryBudget`, default 1 GiB |
| Parser safety limits | `kMaxLayerDepth` 128 (deeper groups flattened with a diagnostic); diagnostics capped at 4096 items / 1 KiB message / 512-byte path; saturating `Rect` accessors |
| Fuzzing | libFuzzer reader and writer round-trip targets under `fuzz/`; bounded campaign and minimized regressions (section 8.1) |

`ReadOptions::decodeChannels` and `decodeComposite` let a caller skip pixel
decode while keeping structure. Over-budget reads fail with
`ErrorCode::MemoryBudgetExceeded` instead of returning partially decoded data.
Lazy/streaming channel decode remains the next P1 slice.

Tests live in `tests/`, fixtures in `tests/fixtures/` with a SHA-256
`manifest.json`; `tools/generate_fixtures.py` regenerates them at authoring
time with psd-tools. Tests do not invoke Python.

Development validation also parsed the 59 PSDs present in the consumer
checkouts (Sunder/Mica/AnimeEffects/see-through). Layer tree structure matched
psd-tools exactly, and every decoded raw/RLE channel had the same FNV-1a hash;
the only extra channels exposed were the zero-area channels on group records.

### 1.2 Writer (P2)

The writer serializes the neutral model back to PSD or PSB:

| Feature | P2 |
|---|---|
| Formats | PSD v1 and PSB v2 |
| Color modes | RGB and grayscale |
| Depths | 8 and 16-bit; sample conversion is not performed |
| Layers | Pixel layers, nested groups (open/closed section records), IDs, Unicode names, visibility flags, opacity, fill opacity, blend fourcc, clipping |
| Masks | `-2`/`-3` rectangles and flags; mask parameter bytes preserved |
| Channels | Raw and RLE for layers and the merged composite |
| Unknown data | Image resources, global/layer additional-info blocks, blending ranges, mask extras, color-mode data, and global layer mask data preserved byte-for-byte |
| Composite | Caller-supplied `Document::composite`; a missing composite fails with `NotImplemented` unless `writeComposite` is false |
| Explicit failures | 32-bit depth, CMYK/Lab, ZIP/ZIP-prediction channel writing, missing/undecoded channel data, inconsistent masks/rectangles, and depth conversion |

16-bit layer records are written in an `Lr16` global additional-info block;
8-bit records stay in the layer info section. Layer IDs, names, fill opacity,
and section dividers are regenerated from model fields; interpreted source
blocks are not duplicated. Unknown blocks are emitted verbatim when
`preserveUnknown` is true and reported through `Diagnostics` when omitted.
Path writes serialize fully before creating a same-directory temporary and
renaming it, so a failed write does not create a partial destination.

The writer round-trip suite reads every supported fixture (`gray8_1x1`,
`gray8_rle`, `rgb8_raw`, `rgb8_rle` PSD/PSB, `gray16_raw.psb`,
`rgb16_rle`, `rgb16_lr16`, `rgba8_rle`, `resources`) and compares headers,
layer trees, IDs/names/groups/masks, decoded channel bytes, resources, and the
composite. Unsupportable fixtures are asserted to fail with an explicit code
and no output bytes. Authoring-time validation also opened every supported
round-trip output, plus 8↔16-bit PSD/PSB conversions, with psd-tools 1.26.0;
layer trees, layer pixels, composite planes, and preserved resources matched
the source fixtures (only the expected unknown-key warnings were logged).

### 1.3 ZIP channel decode

Compression 2 (ZIP) and 3 (ZIP with prediction) decode for layer channels,
layer-mask channels, and the merged composite, in PSD and PSB at 8, 16, and
32 bits. Each layer channel payload is one zlib stream. The prediction filter
is reversed per row:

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
  is defined and cannot overflow.

ZIP decoding uses zlib when it is available. It is an optional feature, not a
configure-time requirement:

- `PSD_CORE_ENABLE_ZIP=ON` (default) uses the system zlib through
  `find_package(ZLIB)`. The library links it privately, and the installed CMake
  package calls `find_dependency(ZLIB)` for consumers of the static library.
- `PSD_CORE_FETCH_ZLIB=ON` (opt-in) builds a pinned zlib 1.3.1 from source with
  `Z_PREFIX` when the system has none, so the objects live inside psd-core and
  cannot collide with another zlib in the process.
- `PSD_CORE_ENABLE_ZIP=OFF` builds with no zlib dependency at all. Raw and RLE
  channels, and the whole document structure, still read. Reading a channel,
  mask, or merged image that is ZIP-compressed then fails with
  `ErrorCode::UnsupportedFeature` and a message naming the option; it never
  returns empty channel data as if the decode had succeeded. Structure-only
  reads (`decodeChannels=false`, `decodeComposite=false`) still succeed.

If zlib is missing and neither option is set, configure warns and disables ZIP
rather than failing. The resolved state is recorded in the
`PSD_CORE_ZIP_ENABLED` cache variable and in the installed package config.

ZIP **writing** is not implemented; the writer still rejects compression 2/3
with `UnsupportedFeature` even when the samples are decoded, and a caller
re-encodes by setting the channel compression to raw or RLE (section 1.2).

Fixtures in `tests/fixtures/` cover 8/16/32-bit PSD and PSB ZIP and
ZIP-with-prediction layers, a ZIP layer mask, a four-channel merged composite,
a ZIP-prediction composite, single-stream and per-plane composite framing, and
each failure path. `tests/fixtures/zip_sources.txt` records an FNV-1a hash of
every source channel in native sample order; `tests/test_zip.cpp` compares
every decoded channel against it and spot-checks row samples whose prediction
delta wraps at the sample width.

Development validation also decoded two Photoshop-authored documents from
PhotoshopAPI's MIT test corpus (`Compression_ZipPrediction_16bit.psd` and
`..._32bit.psd`, whose layer records live in `Lr16`/`Lr32` blocks) and every
one of the 20 layer-channel dumps per file matched psd-tools byte for byte.
Those files are not vendored: the corpus rule keeps third-party PSD content
out of the repository.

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
- RGB, grayscale, CMYK, and Lab; duotone/multichannel via grayscale/mapped
  fallback where the file permits.
- 8, 16, and 32-bit channels. 32-bit float data is exposed as native channel
  data; conversion is an adapter decision.
- Raw, RLE, ZIP, and ZIP-with-prediction channel compression.
- Pixel layers, groups/folders, layer masks, vector masks (structurally), and
  merged composite.
- Layer IDs (`lyid`), Unicode names (`luni`), visibility, opacity, blend mode,
  clipping, fill opacity, flags, section dividers.
- Image resources, ICC profile, resolution, guides, and unknown resource blocks.
- Text, adjustment, and smart-object layers are structurally exposed; their
  descriptors and raw tagged blocks are preserved. Live execution is out of
  scope.

### 3.2 v1 writer

- PSD and PSB; RGB and grayscale; 8 and 16-bit. CMYK/Lab writing is post-v1.
- Pixel layers, groups, masks, stable layer IDs, names, visibility, opacity,
  blend modes in the supported set, clipping, and flags.
- Raw and RLE channel writing in v1; ZIP writing may follow.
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
(`include/psd/`) are authoritative for 0.1.0; they add `LayerKind::Fill`,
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
  (`BUILD_SHARED_LIBS=ON`) sets `VERSION`/`SOVERSION` (0.1.0 / 0) and is for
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
- Coverage: PSD/PSB, 8/16/32-bit read, layers/groups/masks/IDs, clipping, group
  blend, unknown blocks, raw/RLE/ZIP channels, malformed/truncated files,
  oversized dimensions, and writer round-trips. The same suite runs with
  `PSD_CORE_ENABLE_ZIP=OFF`, where ZIP fixtures assert
  `ErrorCode::UnsupportedFeature` instead of decoded samples.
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

### 8.1 Fuzzing and 0.1.0 hardening

`fuzz/` contains libFuzzer targets; the normal test build does not link the
fuzzer runtime (the CMake option is off by default and requires Clang):

- `psd-fuzz-reader` parses arbitrary bytes three ways: full decode with a
  64 MiB budget, structure-only (`decodeChannels`/`decodeComposite` off), and a
  4 KiB budget. Every successful full parse is written back and re-read. The
  target asserts that layer depth stays within `kMaxLayerDepth`, writer output
  parses, the write/read model digest (headers, resources, unknown blocks,
  layers, masks, channel bytes, composite) is unchanged, and a documented
  unsupported depth conversion emits no output.
- `psd-fuzz-writer` uses documents accepted by the reader and exercises the
  option matrix: same-format round-trip with preserved unknowns and the
  composite, the opposite PSD/PSB container with unknowns dropped and no
  composite, plus a rejected depth conversion. Successful output must parse and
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

Corpus validation uses the development tool (built by
`PSD_CORE_BUILD_TOOLS`, on by default at top level):

```sh
heavygate --build -- cmake --build build -j8
build/psd-core-validate --budget-mb 4096 --roundtrip <dir-or-file>...
```

At 0.1.0 all 36 PSD/PSB files in the Sunder/Mica/AnimeEffects/see-through
checkouts read successfully with a 4 GiB budget, and all 36 reproduced the same
model digest after a writer round-trip (0 unsupported, 0 mismatches).

Known unsupported paths and explicit behavior:

| Path | Reader | Writer |
|---|---|---|
| ZIP / ZIP-with-prediction writing | Read fully for layers, masks, and the merged image (section 1.3) | `UnsupportedFeature`; re-encode by setting the channel compression to raw or RLE |
| 32-bit depth | Read; samples are native big-endian binary32 | `UnsupportedFeature` (`NotImplemented` for depth conversion) |
| CMYK, Lab, Indexed, Duotone, Multichannel, bitmap depth 1 | `UnsupportedFeature` | `UnsupportedFeature` |
| Group nesting > `kMaxLayerDepth` | Flattened at the enclosing level with `LayerStructureRepaired` | `UnsupportedFeature`; flatten the model |
| 8<->16-bit or 32->8/16 sample conversion | n/a | `UnsupportedFeature`; no requantization |
| Vector/user mask parameters | Preserved as raw mask `extra` bytes with `UnsupportedMaskParameters` | Preserved verbatim |
| Missing composite | Null composite, `MissingComposite` diagnostic | `NotImplemented` unless `writeComposite=false` |
| Writer memory | n/a; channels decode under the caller budget | Complete file buffered in memory before the destination is touched; no writer budget option in 0.1.0 |
| Diagnostics overflow | Retained items capped; `suppressed()` reports the rest | Same cap in writer diagnostics |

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

### P1 — Reader — **first slice complete**

- Header, resources, layer records, groups, masks, IDs.
- Raw/RLE channels; 8/16/32-bit; PSD/PSB; `Lr16`/`Lr32`.
- Eager decode under a caller memory budget; `decodeChannels` and
  `decodeComposite` opt-outs.
- **Exit so far:** corpus fixtures parse; malformed/truncated inputs fail with
  diagnostics; ASan/UBSan clean on the test suite; structure and raw/RLE pixel
  output cross-checked against psd-tools on 59 real consumer PSDs.
- **Remaining P1:** lazy/streaming channels, bitmap depth 1 and CMYK/Lab
  readers. Fuzz targets, regression tests, and a
  bounded fuzz gate are in place (section 8.1).

### P2 — Writer and round-trip

- PSD/PSB writer for raster layers/groups/masks/IDs, 8/16-bit, raw/RLE.
- Preserve unknown blocks; report what cannot be preserved.
- Round-trip structure and pixels; no silent loss.
- **Exit:** combined corpus imports and re-exports; consumer round-trip fixtures
  pass.

### P3 — Adapters and migration

- Mica adapter (package + writer), Sunder adapter (tiles + sidecar),
  AnimeEffects adapter (project nodes).
- Keep transitional parsers until each adapter passes; remove duplicate runtime
  paths one at a time.
- **Exit:** no app runs three parsers; each app has a pinned library version and
  its own integration tests.

### P4 — Breadth and hardening

- 32-bit read, CMYK/Lab read, text/smart-object/adjustment structural exposure,
  PSB writer breadth, optional ZIP writing.
- Fuzz, performance, security, and compatibility hardening.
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
