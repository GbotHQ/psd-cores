# Releasing psd-core

`psd-core` is a library other projects vendor or install, so a release is a
build-and-consumption contract, not just a commit. This page is the checklist.

## Version policy

The project follows Semantic Versioning, with the `0.x` rule that the public
API is still allowed to move:

- **MAJOR** (1.0 and later): an incompatible API or observable decoding change.
- **MINOR**: a feature, a new format path, or (while `0.x`) any API change that
  could break a consumer.
- **PATCH**: a bug fix, a security fix, or a packaging-only change that does
  not move the API or decoding behaviour.

`0.x` releases use `SameMinorVersion` compatibility in
`psd-coreConfigVersion.cmake`: a consumer requesting `0.2` will not accept
`0.2`, because minor releases may break the API. Applications pin an exact tag
or commit; they do not track `main`.

The version exists in exactly two places, and the test suite enforces that they
agree:

1. `CMakeLists.txt` — `project(psd-core VERSION x.y.z ...)`
2. `include/psd/version.h` — `PSD_CORE_VERSION_MAJOR/MINOR/PATCH` and
   `PSD_CORE_VERSION_STRING`

`tests/test_model.cpp` receives the CMake project version as
`PSD_TEST_EXPECTED_VERSION` and compares it with `psd::versionString()`, so a
half-done bump fails `ctest`.

## Checklist

Run from a clean checkout of the commit to release. Do not release from a
dirty tree: the consumer test builds committed content via `git archive` and
`git clone`.

1. **Bump the version** in `CMakeLists.txt` and `include/psd/version.h`;
   update `CHANGELOG.md` (move `Unreleased` entries under the new version and
   date).
2. **Full suite, system zlib:**

   ```sh
   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
   cmake --build build --parallel 4
   ctest --test-dir build --output-on-failure
   ```

3. **Full suite, no zlib** (the configuration an application without zlib
   uses). `tools/test-nozip.sh` is the gate: it configures, builds, links and
   runs the suite, and fails unless the ZIP-off cases are the ones that ran
   (the writer once compiled without zlib but did not link).

   ```sh
   tools/test-nozip.sh --release --build-dir build-nozip
   ```

   Equivalent by hand, which the script also checks:

   ```sh
   cmake -S . -B build-nozip -G Ninja -DCMAKE_BUILD_TYPE=Release \
       -DPSD_CORE_ENABLE_ZIP=OFF
   cmake --build build-nozip --parallel 4
   ctest --test-dir build-nozip --output-on-failure
   ```

4. **Shared build** (SONAME and symbol export):

   ```sh
   cmake -S . -B build-shared -G Ninja -DCMAKE_BUILD_TYPE=Release \
       -DBUILD_SHARED_LIBS=ON
   cmake --build build-shared --parallel 4
   ctest --test-dir build-shared --output-on-failure
   ```

5. **Clean-consumer acceptance test.** This is the release gate: it fails if a
   local install is discoverable or if any consumption path picks up the wrong
   psd-core.

   ```sh
   tools/test-consumer.sh --work /tmp/psd-core-consumer
   ```

6. **Inspect an install prefix.** No absolute build/source paths may appear,
   and `LICENSE`, `README.md`, headers, and the CMake package files must be
   present:

   ```sh
   cmake -S . -B build-install -G Ninja -DCMAKE_BUILD_TYPE=Release \
       -DPSD_CORE_BUILD_TESTS=OFF -DPSD_CORE_BUILD_TOOLS=OFF \
       -DCMAKE_INSTALL_PREFIX=/tmp/psd-core-prefix
   cmake --build build-install --parallel 4
   cmake --install build-install
   grep -R -F "$PWD" /tmp/psd-core-prefix/include \
       /tmp/psd-core-prefix/lib/cmake /tmp/psd-core-prefix/share/doc
   ```

   The `grep` must print nothing. The consumer script performs the same check.

7. **License and provenance.** Every new source file has an
   `SPDX-License-Identifier: BSD-2-Clause` header. No GPL code was copied into
   the repository; fixtures are generated or synthetic. Third-party notices
   (currently only the optional fetched zlib, which is not redistributed in the
   source tree) are recorded where they occur.

8. **Tag and publish.** Create an annotated tag `vX.Y.Z` and push it. Publishing
   the source archive and any package-manager recipe is a separate decision;
   the tag is the contract every consumer pins.

9. **Record the release.** Add the tag's date and the test matrix results
   (zlib/no-zlib/shared, consumer test) to the release notes. If a parser
   behaviour changed, the notes must say what changed and which files are
   affected; security fixes are called out separately.

After tagging, downstream pins move deliberately:

- Applications update the vendored snapshot or `GIT_TAG` and re-run their
  adapter tests against the new tag.
- Packagers update their recipe and verify
  `find_package(psd-core CONFIG)` plus `PSD_CORE_ZIP_ENABLED` in a clean
  prefix.

## CI

`.github/workflows/ci.yml` runs the matrix that this checklist expects when a
release commit lands: Linux/macOS/Windows, Release/Debug, system zlib, the
pinned zlib fallback on Windows, the no-zlib configuration everywhere, the
shared-library job, and the clean-consumer test on every Release job. CI is a
backstop, not a replacement: run the checklist locally on the release commit,
because the release is the commit where every claim must have an observed
command behind it.
