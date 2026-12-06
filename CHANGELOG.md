# Changelog

All notable changes to psd-core are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/); the project follows
[Semantic Versioning](https://semver.org/spec/v2.0.0.html) as described in
`docs/releasing.md`. See `PROJECT.md` for the full format-coverage matrix.

## [Unreleased]

### Added

- Lazy channel decode. `ReadOptions::lazyChannels` records every channel's
  payload span (`Channel::dataOffset`, `Channel::width`, `Channel::height`)
  without decoding pixels. `psd::decodeChannel()` decodes one layer, mask, or
  group-section channel from the source bytes; `psd::Reader` owns a source
  snapshot and decodes layer channels, whole layers, and merged-image planes on
  demand. Each call is charged its own `memoryBudget` and fails with
  `MemoryBudgetExceeded` rather than returning partial data. Decoded bytes are
  identical to the eager path, the default read behaviour is unchanged, and
  `decodeChannels`/`decodeComposite` keep their meaning. See `PROJECT.md`
  section 1.7.
- `psd-core-bench --lazy` runs the structure-read-plus-on-demand-decode
  workload, and `--make-synthetic` writes a large generated document so eager
  and lazy peak RSS are comparable without vendoring a large fixture.
- Source consumption is a first-class, tested deployment path: a vendored
  source snapshot with `add_subdirectory()` or `FetchContent` from a pinned tag
  builds `psd-core::psd-core` with no install step, no prefix, and no package
  manager.
- `examples/consumer/` and `tools/test-consumer.sh`: a real consumer built in a
  temporary directory through vendored snapshot, `FetchContent`, and
  `find_package`, with `CMAKE_PREFIX_PATH` empty and a tripwire that fails if
  any installed psd-core is discoverable. Includes no-zlib and shared-library
  variants.
- `PSD_CORE_ENABLE_ZIP` (default ON): ZIP channel decoding is optional. Without
  zlib, raw/RLE and all document structure still read; a ZIP-compressed
  channel, mask, or merged image fails with `ErrorCode::UnsupportedFeature`
  (never empty data), and the message names the option. Structure-only reads
  still work.
- `PSD_CORE_FETCH_ZLIB` (default OFF): a pinned zlib 1.3.1 fallback for systems
  without a zlib development package. It is compiled privately into psd-core
  with `Z_PREFIX` so it cannot collide with a system zlib linked elsewhere in
  the process.
- `PSD_CORE_INSTALL` (default ON standalone, OFF embedded): install/export
  rules are generated only when the project is meant to be installed.
- Shared builds: `BUILD_SHARED_LIBS=ON` now sets `VERSION`/`SOVERSION`
  (0.1.0 / 0) and exports symbols on Windows.
- `README.md`, this changelog, `docs/releasing.md`, and
  `docs/animeeffects-migration.md`.
- CI matrix (`.github/workflows/ci.yml`): Linux/macOS/Windows, Release/Debug,
  system zlib and no-zlib, plus a shared-library job. The consumer test runs on
  every Release job.

### Changed

- Install rules, the ccache launcher, the warning policy, and `enable_testing()`
  are inactive when psd-core is embedded. An embedding project's compiler
  launcher and test tree are never modified.
- `LICENSE` and `README.md` are installed to `${CMAKE_INSTALL_DOCDIR}`; the
  package config records `PSD_CORE_ZIP_ENABLED` and requests zlib only when the
  library was built against a system zlib.
- The test suite compares `psd::versionString()` against the CMake project
  version, so `include/psd/version.h` and `CMakeLists.txt` cannot drift.
- Top-level builds of the test suite and tools remain on by default; embedded
  builds default them off.

### Fixed

- `PSD_CORE_ENABLE_ZIP=OFF` now links. `src/writer/writer.cpp` called
  `detail::encodeZipChannel`, `detail::applyZipPrediction` and
  `detail::encodeZlibStream` unconditionally while `zip_codec.cpp` is only
  compiled with ZIP support, so the library archive built but every executable
  linking it failed with undefined references. The writer's ZIP calls are now
  behind `PSD_CORE_HAS_ZIP`; a no-zlib build refuses a `Zip` or `ZipPrediction`
  channel or merged image with `ErrorCode::UnsupportedFeature` naming the
  option, and keeps writing raw and RLE. `tools/test-nozip.sh` is the gate: it
  configures, builds, links and runs the suite with ZIP off, and fails unless
  the ZIP-off cases are in the suite and the ZIP-enabled ones are not. The
  no-zlib test branches (now including
  `writer_refuses_zip_channels_without_zlib`) actually run.
- A no-zlib build no longer fails at configure time on a hard
  `find_package(ZLIB REQUIRED)`; the ZIP feature is the only thing that turns
  off, and the configure step says so.
- Installing from an embedded build no longer leaks psd-core's install rules
  into the parent project.

## [0.1.0] - 2026-12-01

Initial library slice: PSD/PSB reader for RGB and grayscale at 8/16/32 bits,
raw/RLE/ZIP/ZIP-with-prediction channels, merged composite, layer tree, groups,
masks, IDs/names, unknown-block preservation, bounded decode and diagnostics;
PSD/PSB writer for 8/16-bit RGB/grayscale layers, groups, masks, and raw/RLE
channels with atomic path writes; libFuzzer reader/writer targets and a
regression corpus. See `PROJECT.md` for details.
