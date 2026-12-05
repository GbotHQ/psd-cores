# Migrating AnimeEffects to psd-core

**Status:** proposal for the AnimeEffects maintainers. This document describes a
reviewable change to AnimeEffects; it does not make one. The psd-core branch
that contains this file changes no AnimeEffects file, does not tag or publish a
release, and does not assume that AnimeEffects has an ImGui, FetchContent, or
FFmpeg-based build.

**Audience:** AnimeEffects reviewers and contributors who have to keep the
application buildable on a stock Qt toolchain.

**Evidence:** AnimeEffects `upstream/master` at `abb4b880`, and the
`feat/recovered-2026-10-28` branch at `279b2f11`, read read-only. Where the two
differ, this document describes upstream first: it is what contributors build.

---

## 1. What AnimeEffects looks like today

At the commits above, AnimeEffects builds its small dependencies from vendored
source under `src/deps/`, wired with `add_subdirectory`:

- **pugixml 1.14** — complete upstream source, license, and upstream
  `CMakeLists.txt` in `src/deps/pugixml`, added as a subdirectory.
- **zip_file.h** — Thomas Fussell's MIT-licensed header bundling miniz 1.15
  (public domain), also vendored in `src/deps`.
- **Qt** — found from the system.
- There are **no git submodules** (`.gitmodules` is absent) and, on upstream,
  **no FetchContent**.

The `feat/recovered-2026-10-28` branch additionally carries work-in-progress
FetchContent for Dear ImGui, FFmpeg via pkg-config, and an `AE_CANVAS_PAINTER`
switch that leaves the ImGui canvas path dormant. That work is not upstream
and is being removed on another branch, so it is **not** a precedent to copy.
The only upstream pattern that matters here is: vendored source in `src/deps`,
`add_subdirectory`, no install prefix, no network at configure time.

Two consequences for psd-core:

1. The primary integration must look like pugixml, not like a package
   dependency: a source snapshot in `src/deps/psd-core`, added as a
   subdirectory.
2. AnimeEffects currently has **no zlib development dependency**. Its PSD
   reader supports raw and RLE channels only; ZIP-compressed PSD channels are
   rejected. The vendored `zip_file.h`/miniz is a header-only archive helper,
   not a PSD channel decoder. A psd-core that hard-requires
   `find_package(ZLIB REQUIRED)` would add a new prerequisite to every
   AnimeEffects build, especially on Windows. It must not.

## 2. Proposed integration (primary): vendored snapshot + `add_subdirectory`

Vendor a psd-core **release tag** under `src/deps/psd-core`, exactly like
pugixml: full source, `LICENSE`, and provenance note included; no `.git`, no
submodule, no install step.

```sh
# In the psd-core repository, for the tag to vendor:
git archive --format=tar.gz --prefix=psd-core/ vX.Y.Z \
    > psd-core-vX.Y.Z.tar.gz
```

Extract under `src/deps/psd-core/`, then add a one-line provenance file
(`src/deps/psd-core/VENDORED.md`) recording the tag, the archive SHA-256, and
the BSD-2-Clause license. Updating the dependency is then a reviewable diff of
vendored source, the same as a pugixml update.

In the AnimeEffects CMake build:

```cmake
# src/deps/CMakeLists.txt (or the top-level list that already adds pugixml)
set(PSD_CORE_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
set(PSD_CORE_BUILD_TOOLS    OFF CACHE BOOL "" FORCE)
set(PSD_CORE_BUILD_FUZZERS  OFF CACHE BOOL "" FORCE)
set(PSD_CORE_INSTALL        OFF CACHE BOOL "" FORCE)
set(PSD_CORE_ENABLE_ZIP     OFF CACHE BOOL "" FORCE)
add_subdirectory(src/deps/psd-core EXCLUDE_FROM_ALL)

# Where the PSD adapter lives:
target_link_libraries(animeeffects_core PRIVATE psd-core::psd-core)
```

Notes for the reviewer:

- `PSD_CORE_ENABLE_ZIP=OFF` means psd-core has **no zlib dependency at all**.
  This is the default-safe setting for AnimeEffects because its current PSD
  reader rejects ZIP channels too. PSDs that AnimeEffects can import today
  (PSD v1, RGB, 8-bit, raw/RLE) continue to import.
- Nothing is installed, no prefix is consulted, and the embedded build does
  not add install rules, tests, or tools to AnimeEffects. The target
  `psd-core::psd-core` is usable immediately after `add_subdirectory`.
- psd-core is C++20, standard library only, no Qt. It uses exceptions
  internally and converts every format failure to `psd::Result<T>` at the API
  boundary; AnimeEffects does not need to enable anything new.
- The library reads RGB **and grayscale** at 8/16/32 bits, and PSD/PSB. That is
  wider than the current AnimeEffects reader. The adapter can keep
  AnimeEffects' present policy (RGB 8-bit only) until its document model grows
  16-bit and grayscale support; the library does not force it.

## 3. Alternative: FetchContent

If the maintainers decide they want to fetch dependencies instead of vendoring
them, psd-core supports it, but it is **not** the proposed default and must not
be justified by the dormant ImGui work:

```cmake
include(FetchContent)
FetchContent_Declare(psd_core
    GIT_REPOSITORY https://example.invalid/psd-cores.git
    GIT_TAG vX.Y.Z            # release tag, not a commit SHA with GIT_SHALLOW
    GIT_SHALLOW TRUE)
set(PSD_CORE_ENABLE_ZIP OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(psd_core)
target_link_libraries(animeeffects_core PRIVATE psd-core::psd-core)
```

The dependency is named `psd_core` (underscore) so the offline override is
`FETCHCONTENT_SOURCE_DIR_PSD_CORE=/path/to/psd-core`; the project, target, and
package names stay `psd-core`. As with a vendored snapshot, no install prefix
and no zlib are needed. The trade-off is that a fresh configure needs network
unless the override is set, which is why the vendored snapshot is the primary
recommendation for an upstream application.

## 4. Alternative: system package (`find_package`)

For distributions that package psd-core:

```cmake
option(ANIMEEFFECTS_USE_SYSTEM_PSD_CORE "Use an installed psd-core" OFF)
if(ANIMEEFFECTS_USE_SYSTEM_PSD_CORE)
    find_package(psd-core 0.2 CONFIG REQUIRED)
else()
    add_subdirectory(src/deps/psd-core EXCLUDE_FROM_ALL)
endif()
target_link_libraries(animeeffects_core PRIVATE psd-core::psd-core)
```

A package built with ZIP support pulls in zlib through its CMake config
(`find_dependency(ZLIB)`); a package built with `PSD_CORE_ENABLE_ZIP=OFF` does
not. The config records `PSD_CORE_ZIP_ENABLED`, so the application can state at
runtime whether ZIP PSDs are supported. AnimeEffects' default build stays on
the vendored snapshot.

## 5. Licensing

- psd-core is **BSD-2-Clause**. AnimeEffects stays **GPLv3**.
- BSD-2-Clause is compatible with GPLv3 in this direction: the combined work
  may be distributed under GPLv3. The BSD-2-Clause terms remain in force for
  psd-core itself, so the copyright notice and license text must be preserved.
- What to keep:
  - `src/deps/psd-core/LICENSE` (installed by psd-core's own install rules too)
  - the `SPDX-License-Identifier: BSD-2-Clause` headers in psd-core sources
  - a line in AnimeEffects' third-party notices/about box: "psd-core,
    BSD-2-Clause, Copyright the psd-core contributors"
  - the provenance note (`VENDORED.md`) with tag and checksum
- No AnimeEffects GPL code is copied into psd-core. The library was built
  against AnimeEffects' behaviour as a black-box reference; contributors must
  not paste GPL code into psd-core, and review should reject any patch that
  looks transcribed.
- The optional zlib fallback (`PSD_CORE_FETCH_ZLIB=ON`) is not used by the
  proposed AnimeEffects build and is not redistributed in the psd-core source
  tree.

## 6. Adapter boundary: what AnimeEffects keeps

psd-core owns decoding and encoding. AnimeEffects owns everything users see.
The migration is only acceptable if each of these behaviours moves to an
AnimeEffects adapter and stays observable in tests, not silently disappears:

| Behaviour today | Where it lives after migration |
|---|---|
| Text layers filtered out of the imported document (`img::Util::TextFilter`) | **AnimeEffects adapter.** psd-core exposes `LayerKind::Text`, the layer record, and the raw text-engine descriptor blocks; it does not decide which layers an application imports. |
| "Masks are parsed but not composited" reporting | **AnimeEffects adapter.** psd-core exposes `Layer::mask`, real/user mask rects/flags, and `-2`/`-3` channels, and never composites. The adapter keeps the user-facing note and whether the mask is applied. |
| Flattened PSD imported as one merged layer | **AnimeEffects adapter.** psd-core exposes both `Document::layers` and `Document::composite`; an empty layer tree with a composite is a normal, readable document. |
| Progress reporting during import | **AnimeEffects adapter.** `psd::read` is synchronous and has no progress callback. The adapter reports at file/phase granularity (open, parse, convert, build nodes); a lazy/chunked API is a future psd-core slice and must not be assumed in this PR. |
| Specific "unsupported mode/depth" error strings | **AnimeEffects adapter.** psd-core returns `Status{code, message, offset}` with `ErrorCode::UnsupportedFeature` and a descriptive message. The adapter maps codes to AnimeEffects' existing, specific messages and keeps the mode/depth names. A generic "PSD import failed" would be a regression. |
| RGB-8-bit-only import policy | **AnimeEffects adapter.** The library reads more (grayscale, 16/32-bit, PSB); the adapter chooses what its document model accepts and rejects the rest with the same clear message as today. |
| Layer identity and naming | psd-core supplies `Layer::psdId` (stable match key), `name`/`unicodeName`, groups, clipping, opacity, blend mode, and flags. AnimeEffects maps them to its nodes. |

Two adapter rules worth writing into the PR description:

1. **Do not delete the current `src/img/PSDReader.cpp` in the first PR.** Keep
   it as a black-box oracle and add differential tests over AnimeEffects'
   existing corpus: same layer tree, same names/IDs, same raw/RLE channel
   bytes, same text-layer filtering, same flattened-import result, same
   unsupported-mode/depth messages. Remove the old reader only after that suite
   is green on every file AnimeEffects can import today.
2. **Do not let the library acquire application policy.** If the adapter needs
   a cap, a progress hook, or a text filter, it belongs in AnimeEffects. A
   patch to psd-core that adds AnimeEffects' document model or import policy
   should be rejected in review.

## 7. Suggested PR sequence for the AnimeEffects maintainers

Each step is independently reviewable and reversible:

1. **Vendor only.** Add `src/deps/psd-core` at a release tag with
   `add_subdirectory(... EXCLUDE_FROM_ALL)` behind `ANIMEEFFECTS_PSD_CORE=OFF`
   (default). No adapter code yet. Verification: the application builds
   unchanged on Linux/macOS/Windows with Qt only; no zlib, no network, no
   install prefix.
2. **Adapter behind a flag.** Implement the AnimeEffects adapter that maps
   `psd::Document` to the existing import result, including the behaviours in
   section 6. Keep the old reader selected by default.
3. **Differential tests.** Add the corpus tests from section 6 and make them
   mandatory. Fix adapter gaps, not library semantics.
4. **Flip the default.** Enable the adapter for normal builds once the
   differential tests pass. Keep a documented escape hatch for one release.
5. **Remove the old reader.** Separate PR, after the escape hatch has had a
   release cycle.

## 8. How to verify the integration locally (once step 1 exists)

The psd-core side of this proposal is tested by
`tools/test-consumer.sh`, which builds a real consumer from a vendored
snapshot, through FetchContent, and against an install prefix with
`CMAKE_PREFIX_PATH` empty, plus a no-zlib variant. For an AnimeEffects
checkout with step 1 applied, the equivalent checks are:

```sh
# No psd-core installed anywhere; no zlib on the machine or in the prefix.
rm -rf build-psdcheck
cmake -S . -B build-psdcheck -DCMAKE_BUILD_TYPE=Release \
    -DANIMEEFFECTS_PSD_CORE=OFF
grep PSD_CORE_ZIP_ENABLED build-psdcheck/CMakeCache.txt      # OFF
grep -i zlib build-psdcheck/CMakeCache.txt || true           # no zlib found
cmake --build build-psdcheck --parallel 4
```

If `PSD_CORE_ZIP_ENABLED` is not `OFF` in that configuration, the embedding is
not using the no-dependency path and the Windows story is not solved. If
`psd-core_DIR` appears in the cache, something resolved an installed package
instead of the vendored snapshot; that must be fixed before merge.

## 9. Decisions requested from the maintainers

- **Vendored snapshot (default) or FetchContent?** The proposal is the
  snapshot, to match pugixml and keep configure offline.
- **Old reader retention.** Keep `src/img/PSDReader.cpp` as an oracle for the
  differential tests for at least one release? The proposal says yes.
- **ZIP.** AnimeEffects' PSD path does not need it today; confirm that
  `PSD_CORE_ENABLE_ZIP=OFF` is acceptable for the first migration, with ZIP
  PSDs reported through the adapter's existing "unsupported" message.
- **Corpus licensing.** Which of AnimeEffects' test PSDs can be used in
  differential tests, and can any be contributed to psd-core's generated
  corpus? psd-core keeps third-party PSDs out of its repository unless their
  license is clear.

Nothing in this document is a unilateral change: the psd-core branch is
packaging and documentation work that the AnimeEffects maintainers can accept,
modify, or decline independently.
