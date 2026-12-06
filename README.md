# psd-core

A neutral PSD/PSB reader and writer in C++20, with no UI toolkit, no
application model, and no policy beyond the format. It is the shared parsing
and writing core for Mica, Sunder, and AnimeEffects; each application keeps its
own adapter for project nodes, rasterization, and packaging.

- **License:** BSD-2-Clause (see `LICENSE`). GPLv3-compatible, so GPL
  applications can embed it.
- **Library/target:** `psd-core`, namespaced `psd-core::psd-core`.
- **Design and status:** `PROJECT.md` is the authoritative specification and
  feature matrix.
- **Changes:** `CHANGELOG.md`.

## Consuming psd-core

psd-core is meant to be built from source inside the consuming project. An
install step and a package manager are supported for packagers, but they are not
required: a fresh checkout plus a C++20 compiler is enough.

### 1. Vendored source snapshot (the application path)

Applications vendor a copy of the psd-core source (like any other small
third-party library) and add it to the build:

```cmake
# third_party/psd-core is a copy of this repository at a pinned release tag.
set(PSD_CORE_BUILD_TESTS OFF CACHE BOOL "" FORCE)   # the defaults already
set(PSD_CORE_BUILD_TOOLS OFF CACHE BOOL "" FORCE)   # are OFF when embedded
set(PSD_CORE_ENABLE_ZIP OFF CACHE BOOL "" FORCE)    # optional; see below
add_subdirectory(third_party/psd-core EXCLUDE_FROM_ALL)

target_link_libraries(my-app PRIVATE psd-core::psd-core)
```

No install, no prefix, no `find_package`, and nothing global is modified:
psd-core does not call `enable_testing()` in a parent project, does not change
the parent's compiler launcher or warning flags, and does not add install rules
unless it is the top-level project or `PSD_CORE_INSTALL=ON`.

### 2. FetchContent (alternative)

If the project prefers to fetch its dependencies:

```cmake
include(FetchContent)
FetchContent_Declare(psd_core
    GIT_REPOSITORY https://example.invalid/psd-cores.git
    GIT_TAG v0.2.0
    GIT_SHALLOW TRUE)
set(PSD_CORE_ENABLE_ZIP OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(psd_core)
target_link_libraries(my-app PRIVATE psd-core::psd-core)
```

The dependency is declared as `psd_core` (underscore) so the offline override
is `FETCHCONTENT_SOURCE_DIR_PSD_CORE=/path/to/psd-core`; the project, target,
and package names remain `psd-core`. Pin a release tag; do not track `main`.

### 3. Installed package (packagers)

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build
cmake --install build
```

```cmake
find_package(psd-core 0.2 CONFIG REQUIRED)
target_link_libraries(my-app PRIVATE psd-core::psd-core)
```

The package config defines `psd-core::psd-core`, records
`PSD_CORE_ZIP_ENABLED`, and requests zlib only when the library was built
against a system zlib. Installed headers are `psd/*.h`; `LICENSE` and this
README go to `${CMAKE_INSTALL_DOCDIR}`.

## Build options

| Option | Default | Meaning |
|---|---|---|
| `PSD_CORE_BUILD_TESTS` | ON standalone, OFF embedded | Build and register the test suite |
| `PSD_CORE_BUILD_TOOLS` | ON standalone, OFF embedded | Build `psd-core-validate` |
| `PSD_CORE_BUILD_FUZZERS` | OFF | libFuzzer targets (Clang only) |
| `PSD_CORE_WARNINGS_AS_ERRORS` | ON standalone, OFF embedded | `-Werror` / `/WX` for psd-core's own targets |
| `PSD_CORE_INSTALL` | ON standalone, OFF embedded | Generate install/export rules |
| `PSD_CORE_ENABLE_ZIP` | ON | Decode ZIP and ZIP-with-prediction channels (needs zlib) |
| `PSD_CORE_FETCH_ZLIB` | OFF | Build a pinned zlib when the system has none |

`BUILD_SHARED_LIBS=ON` builds `libpsd-core` with `VERSION`/`SOVERSION` (0.2.0 /
0). Static is the default; it is the recommended shape for application
embedding.

## ZIP support is optional

ZIP (deflate) channel decoding is the only third-party dependency. In order:

1. `PSD_CORE_ENABLE_ZIP=ON` (default) uses the system zlib when
   `find_package(ZLIB)` succeeds.
2. With `PSD_CORE_FETCH_ZLIB=ON`, a pinned zlib 1.3.1 is downloaded and
   compiled privately into psd-core when the system has none. This enables the
   C language for the zlib sources; everything else about the build is
   unchanged.
3. With `PSD_CORE_ENABLE_ZIP=OFF`, psd-core has no zlib dependency at all.
   Raw and RLE channels (and all PSD structure) read and write normally;
   reading a document whose channel, mask, or merged image uses ZIP fails with
   `ErrorCode::UnsupportedFeature` and a message naming the option. It never
   returns empty channel data as if the decode had succeeded. Structure-only
   reads (`ReadOptions::decodeChannels` and `decodeComposite` off) still work.
   Writing is symmetric: a channel or merged image declared `Zip` or
   `ZipPrediction` fails with `UnsupportedFeature` naming the option instead of
   being stored under a compression the caller did not ask for.

If zlib is missing and neither `PSD_CORE_FETCH_ZLIB=ON` nor
`PSD_CORE_ENABLE_ZIP=OFF` is given, configure prints a warning and builds with
ZIP disabled rather than failing. The resolved state is available to consumers
as `PSD_CORE_ZIP_ENABLED` (and in the installed package config).

## Lazy channel decode

Eager decoding is still the default, but a large layered document can be read
structure-first and decoded one channel at a time:

```cpp
psd::ReadOptions options;
options.lazyChannels = true;
auto reader = psd::Reader::open("large.psd", options);
if (!reader.ok()) { /* handle status */ }
const psd::Document& document = reader.value().document();
auto red = reader.value().decodeChannel(document.layers[0].channels[0]);
auto layer = reader.value().decodeLayer(document.layers[0]);
auto composite0 = reader.value().decodeCompositeChannel(0);
```

The reader owns a snapshot of the source bytes; a returned
`std::shared_ptr<const ChannelData>` owns its plane and stays valid after the
reader is destroyed. Each decode call has its own memory budget (the reader's
`memoryBudget` unless overridden), and an over-budget plane fails with
`ErrorCode::MemoryBudgetExceeded` instead of returning partial data. Residency
is whatever the caller keeps. `psd::decodeChannel(bytes, channel)` is the same
entry point without the owning reader for layer, mask, and group channels.
The design, per-codec bounds, and measurements are in `PROJECT.md` section 1.7
and section 8.7.

## Building and testing

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build
ctest --test-dir build --output-on-failure
```

The suite is offline and uses the generated fixtures in `tests/fixtures/`.
`PSD_CORE_ENABLE_ZIP=OFF` builds the same suite with the ZIP-specific cases
switched to the unsupported-feature assertions. That configuration is a gate,
not an afterthought: `tools/test-nozip.sh` configures, builds, links and runs
it, and fails unless the ZIP-off cases are the ones that ran (the writer once
compiled without zlib but did not link).

Consumer proof: `tools/test-consumer.sh` builds `examples/consumer` in a
temporary directory as a vendored snapshot (`add_subdirectory`), through
`FetchContent`, and through `find_package` against a temporary install prefix,
with `CMAKE_PREFIX_PATH` empty and no psd-core installed. It also builds the
no-zlib and shared-library variants.

## Documentation

- `PROJECT.md` — format coverage, API shape, invariants, milestones.
- `docs/animeeffects-migration.md` — integration recipe for AnimeEffects.
- `docs/releasing.md` — version policy and release checklist.
- `CHANGELOG.md`
