#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
#
# Acceptance test for the PSD_CORE_ENABLE_ZIP=OFF configuration: configure,
# build, link and run the whole suite with no zlib.
#
# This exists because the configuration used to compile and fail to link: the
# writer called the ZIP encoder unconditionally while zip_codec.cpp is only
# compiled with ZIP support. A build that stops at the library archive hides
# that (only the executables link the code), and a suite that quietly skipped
# its ZIP cases would run green while covering none of the option, so this
# script fails unless all of the following hold:
#
#   1. configure resolved PSD_CORE_ZIP_ENABLED=OFF (the option was not
#      overridden by a cached build directory),
#   2. every target links: the library, psd-core-tests, and the tools,
#   3. ctest is green,
#   4. the ZIP-off cases are in the suite and the ZIP-enabled ones are not,
#   5. psd-core-tests does not link libz.
#
# Usage: tools/test-nozip.sh [--build-dir DIR] [--debug] [--generator NAME]
#                            [--build-only] [--no-build]
#
# One shot (configure, build, test):
#   heavygate --tree build-nozip --build -- tools/test-nozip.sh
#
# Split so the tests do not hold a build slot:
#   heavygate --tree build-nozip --build -- cmake --build build-nozip -j8
#   heavygate --shared --tree build-nozip -- tools/test-nozip.sh --no-build
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)

build_dir="$root/build-nozip"
build_type=Debug
generator=""
run_build=1
run_test=1

usage() {
    # The header is the usage text: everything between the shebang and the
    # first non-comment line, without the leading "# ".
    awk 'NR == 1 { next } /^[^#]/ { exit } { sub(/^# ?/, ""); print }' \
        "${BASH_SOURCE[0]}"
}

while (($#)); do
    case "$1" in
        --build-dir)
            build_dir=${2:?--build-dir needs a directory}
            shift 2
            ;;
        --debug)
            build_type=Debug
            shift
            ;;
        --release)
            build_type=Release
            shift
            ;;
        --generator)
            generator=${2:?--generator needs a name}
            shift 2
            ;;
        --build-only)
            run_test=0
            shift
            ;;
        --no-build)
            run_build=0
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "test-nozip: unknown argument '$1'" >&2
            usage >&2
            exit 64
            ;;
    esac
done

fail() {
    echo "FAIL: $*" >&2
    exit 1
}

pass() {
    echo "PASS: $*"
}

generator_args=()
if [[ -n "$generator" ]]; then
    generator_args=(-G "$generator")
else
    case "$(uname -s)" in
        MINGW*|MSYS*|CYGWIN*) generator_args=() ;;  # default Visual Studio
        *) generator_args=(-G Ninja) ;;
    esac
fi

echo "== no-zip configuration =="
echo "  source     : $root"
echo "  build dir  : $build_dir"
echo "  build type : $build_type"

# PSD_CORE_ENABLE_ZIP=OFF is the contract; CMAKE_DISABLE_FIND_PACKAGE_ZLIB
# would only be an unused-variable warning here, because the option already
# stops configure from looking for zlib at all.
cmake -S "$root" -B "$build_dir" "${generator_args[@]}" \
    "-DCMAKE_BUILD_TYPE=$build_type" \
    -DPSD_CORE_ENABLE_ZIP=OFF

# A reused build directory keeps its old cache, so a tree configured with ZIP
# on would otherwise pass every other check while testing nothing.
zip_state=$(grep '^PSD_CORE_ZIP_ENABLED:INTERNAL=' \
    "$build_dir/CMakeCache.txt" | cut -d= -f2 || true)
[[ "$zip_state" == "OFF" ]] || fail "configure resolved PSD_CORE_ZIP_ENABLED=$zip_state, expected OFF.
Use a fresh build directory, or remove the stale cache entry."
zlib_search=$(grep -E '^ZLIB_(INCLUDE_DIR|LIBRARY)' "$build_dir/CMakeCache.txt" || true)
[[ -z "$zlib_search" ]] || fail "the no-zip configure still has a zlib lookup in its cache:
$zlib_search
A build directory that was configured with ZIP on keeps those entries; use a
fresh one."
pass "configure resolved PSD_CORE_ZIP_ENABLED=OFF without looking for zlib"

if [[ $run_build -eq 1 ]]; then
    # No --parallel: CMAKE_BUILD_PARALLEL_LEVEL is what heavygate's memgate
    # lane sets, and a fixed -j here would overrun the slot the gate gave us.
    # Every default target is built, so the library, psd-core-tests and the
    # tools all have to link.
    cmake --build "$build_dir" --config "$build_type" || fail "build failed"
    pass "library, psd-core-tests and tools built and linked"
else
    test -f "$build_dir/CMakeCache.txt" || fail "$build_dir is not configured"
    pass "build skipped (--no-build)"
fi

if [[ $run_test -eq 0 ]]; then
    pass "no-zip gate (build only)"
    exit 0
fi

# The suite has to contain the ZIP-off cases and only those: catch_discover_tests
# names each ctest entry after its TEST_CASE, so the inventory is observable.
inventory=$(ctest --test-dir "$build_dir" -C "$build_type" -N) ||
    fail "ctest could not enumerate the suite (is psd-core-tests built?)"

require_case() {
    grep -q -E "Test +#[0-9]+: $1\$" <<<"$inventory" ||
        fail "the no-zip suite is missing the case '$1'.
The PSD_CORE_HAS_ZIP=0 branches of the tests did not compile in, so the
configuration would pass without testing anything."
}

refuse_case() {
    if grep -q -E "Test +#[0-9]+: $1\$" <<<"$inventory"; then
        fail "the no-zip suite contains the ZIP-enabled case '$1'.
A build that only looks ZIP-off is not ZIP-off."
    fi
}

# Written for, and only reachable from, the #else side of PSD_CORE_HAS_ZIP.
require_case zip_channels_report_unsupported_feature
require_case zip_channels_can_still_be_skipped
require_case writer_refuses_zip_channels_without_zlib
# Require decoded ZIP samples, so they cannot exist without zlib.
refuse_case zip_fixtures_match_source_samples
refuse_case zip_layer_fixture_is_decoded
refuse_case zip_prediction_wraps_at_sample_width
pass "suite has the ZIP-off cases and none of the ZIP-enabled ones"

if [[ "$(uname -s)" == "Linux" ]] && command -v ldd >/dev/null 2>&1; then
    test_binary=$(find "$build_dir" -type f -name psd-core-tests -print -quit)
    [[ -n "$test_binary" ]] || fail "psd-core-tests was not built"
    if ldd "$test_binary" | grep -q 'libz\.'; then
        ldd "$test_binary" >&2
        fail "the no-zip test binary still links libz"
    fi
    pass "psd-core-tests does not link libz"
fi

jobs=${CTEST_PARALLEL_LEVEL:-4}
ctest --test-dir "$build_dir" -C "$build_type" -j "$jobs" \
    --output-on-failure || fail "the no-zip suite failed"

pass "no-zip gate (PSD_CORE_ENABLE_ZIP=OFF configures, links, and passes)"
