#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
#
# Acceptance test for psd-core as a dependency: build examples/consumer in a
# temporary directory, with no psd-core installed anywhere and
# CMAKE_PREFIX_PATH empty, through every supported consumption path.
#
#   1. vendored source snapshot + add_subdirectory   (the application path)
#   2. FetchContent from a local git repository       (the alternative)
#   3. find_package against a temporary install prefix (the packager path)
#   4. 1-3 with ZIP disabled and zlib made unfindable  (the no-dependency path)
#   5. a shared-library install with VERSION/SOVERSION
#
# The script fails loudly if a local psd-core install is discoverable, if a
# target comes from anywhere other than the intended source/prefix, if the
# embedded build adds install rules, or if the installed tree contains an
# absolute path back to this checkout. It needs no network except with
# --fetch-zlib.
#
# Usage: tools/test-consumer.sh [--work DIR] [--debug] [--keep]
#                               [--static-only] [--fetch-zlib] [--generator G]
#
# Under heavygate, give it its own tree so the build and the test cannot share
# a directory:
#   heavygate --build --tree /tmp/psd-consumer -- tools/test-consumer.sh \
#       --work /tmp/psd-consumer
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)

build_type=Release
work=""
keep=0
run_shared=1
fetch_zlib=0
generator=""

usage() {
    sed -n '3,30p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
}

while (($#)); do
    case "$1" in
        --work)
            work=${2:?--work needs a directory}
            shift 2
            ;;
        --debug)
            build_type=Debug
            shift
            ;;
        --keep)
            keep=1
            shift
            ;;
        --static-only)
            run_shared=0
            shift
            ;;
        --fetch-zlib)
            fetch_zlib=1
            shift
            ;;
        --generator)
            generator=${2:?--generator needs a name}
            shift 2
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "test-consumer: unknown argument '$1'" >&2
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

# CMake and compilers are native programs on Windows; convert MSYS paths so
# they do not receive /c/... style arguments.
native_path() {
    if command -v cygpath >/dev/null 2>&1; then
        cygpath -m "$1"
    else
        printf '%s' "$1"
    fi
}

# The snapshot and FetchContent modes build committed content (git archive /
# git clone), so an acceptance run must start from a clean tree: otherwise the
# result would describe something nobody can reproduce from the commit.
if [[ -n "$(git -C "$root" status --porcelain)" ]]; then
    cat >&2 <<EOF
FAIL: '$root' has uncommitted changes.
The vendored-snapshot and FetchContent modes build committed content only.
Commit the change (or run the test on a clean checkout) and retry.
EOF
    exit 1
fi

if [[ -z "$work" ]]; then
    work=$(mktemp -d "${TMPDIR:-/tmp}/psd-core-consumer.XXXXXX")
else
    # --work may arrive as a native Windows path (for example RUNNER_TEMP in
    # GitHub Actions) while the rest of this script is POSIX shell.
    if command -v cygpath >/dev/null 2>&1 && [[ "$work" =~ ^[A-Za-z]:[\\/] ]]; then
        work=$(cygpath -u "$work")
    fi
    mkdir -p "$work"
    work=$(cd "$work" && pwd)
fi
run_dir="$work/run"
rm -rf "$run_dir"
mkdir -p "$run_dir"

cleanup() {
    if [[ $keep -eq 1 ]]; then
        echo "kept work directory: $work"
    else
        rm -rf "$run_dir"
    fi
}
trap cleanup EXIT

home="$run_dir/home"
mkdir -p "$home"

# Never let the machine's own psd-core installation (or a stale package cache)
# satisfy any step. The tripwire below proves it before anything is built.
scrubbed_env=(HOME="$(native_path "$home")")
unset_args=()
for var in CMAKE_PREFIX_PATH PSD_CORE_DIR psd-core_DIR ZLIB_ROOT ZLIB_ROOT_DIR; do
    unset_args+=(-u "$var")
done

cmake_run() {
    env "${unset_args[@]}" "${scrubbed_env[@]}" cmake "$@"
}

if [[ -n "$generator" ]]; then
    generator_args=(-G "$generator")
else
    case "$(uname -s)" in
        MINGW*|MSYS*|CYGWIN*) generator_args=() ;;  # default Visual Studio
        *) generator_args=(-G Ninja) ;;
    esac
fi

common_flags=(
    "-DCMAKE_BUILD_TYPE=$build_type"
)
# These only matter for configures that call find_package(psd-core); passing
# them to the library's own configure would just be an unused-variable warning.
find_flags=(
    -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF
    -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF
)

echo "== environment =="
echo "  source       : $root"
echo "  build type   : $build_type"
echo "  work dir     : $work"
echo "  scratch HOME : $home"
echo "  CMAKE_PREFIX_PATH: (empty)"

# ---------------------------------------------------------------- tripwire
tripwire="$run_dir/tripwire"
mkdir -p "$tripwire"
cat > "$tripwire/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.20)
project(psd-core-consumer-tripwire NONE)
find_package(psd-core CONFIG QUIET)
if(psd-core_FOUND)
    message(FATAL_ERROR
        "psd-core was found at '${psd-core_DIR}' before any step of this test "
        "ran. The clean-consumer acceptance test needs an environment where "
        "psd-core is not installed; remove it from that prefix or run in a "
        "clean environment.")
endif()
message(STATUS "tripwire: psd-core is not discoverable, as required")
EOF
if ! cmake_run -S "$(native_path "$tripwire")" -B "$(native_path "$tripwire/build")" \
        -DCMAKE_PREFIX_PATH= "${generator_args[@]}" >"$tripwire/configure.log" 2>&1; then
    cat "$tripwire/configure.log" >&2
    fail "a psd-core installation is discoverable with CMAKE_PREFIX_PATH empty.
The clean-consumer test cannot prove anything in this environment.
Unset PSD_CORE_DIR / psd-core_DIR, remove the install from system prefixes,
or run in a clean container (the tripwire log is above)."
fi
pass "no psd-core is discoverable with CMAKE_PREFIX_PATH empty"

# ------------------------------------------------------- mode runner
mode_builds=()

run_mode() {
    local label=$1
    local mode=$2
    local build_dir=$3
    local prefix_path=$4
    shift 4

    local build_native
    build_native=$(native_path "$build_dir")
    echo
    echo "== $label =="
    cmake_run -S "$(native_path "$root/examples/consumer")" -B "$build_native" \
        "${generator_args[@]}" "${common_flags[@]}" "${find_flags[@]}" \
        "-DPSD_CONSUMER_MODE=$mode" \
        "-DCMAKE_PREFIX_PATH=$prefix_path" \
        "$@"
    cmake_run --build "$build_native" --config "$build_type" --parallel 4
    ctest --test-dir "$build_native" -C "$build_type" --output-on-failure
    mode_builds+=("$label")
}

# ------------------------------------------------- 1. vendored snapshot
echo
echo "== vendoring a source snapshot =="
snapshot="$run_dir/snapshot/src/deps/psd-core"
mkdir -p "$snapshot"
git -C "$root" archive HEAD | tar -x -C "$snapshot"
[[ -f "$snapshot/CMakeLists.txt" ]] || fail "git archive HEAD did not produce a psd-core snapshot"
if [[ -e "$snapshot/.git" ]]; then
    fail "the vendored snapshot unexpectedly contains .git"
fi
pass "snapshot extracted to src/deps/psd-core (no .git, no submodule)"

run_mode "vendored snapshot + add_subdirectory (no install)" \
    snapshot "$run_dir/consumer-snapshot" "" \
    "-DPSD_CORE_SOURCE_DIR=$(native_path "$snapshot")"

# An embedded psd-core must not register install rules in the parent project.
embedded_prefix="$run_dir/embedded-install-prefix"
mkdir -p "$embedded_prefix"
cmake_run --install "$(native_path "$run_dir/consumer-snapshot")" \
    --prefix "$(native_path "$embedded_prefix")" --config "$build_type" \
    >"$run_dir/embedded-install.log" 2>&1 ||
    { cat "$run_dir/embedded-install.log" >&2; fail "the embedded consumer's install step failed"; }
if [[ -n "$(find "$embedded_prefix" -mindepth 1 -print -quit)" ]]; then
    find "$embedded_prefix" -mindepth 1 -maxdepth 3 >&2
    fail "the embedded psd-core added install rules to the parent project"
fi
pass "embedded psd-core added no install rules to the parent"

# ------------------------------------------------- 2. FetchContent
branch=$(git -C "$root" rev-parse --abbrev-ref HEAD)
if [[ "$branch" == "HEAD" ]]; then
    git_tag=$(git -C "$root" rev-parse HEAD)
    git_shallow=OFF
else
    git_tag=$branch
    git_shallow=ON
fi
run_mode "FetchContent from a local git repository ($git_tag, shallow=$git_shallow)" \
    fetchcontent "$run_dir/consumer-fetchcontent" "" \
    "-DPSD_CORE_GIT_REPOSITORY=$(native_path "$root")" \
    "-DPSD_CORE_GIT_TAG=$git_tag" \
    "-DPSD_CORE_GIT_SHALLOW=$git_shallow"

# The offline override an application uses when it cannot reach the network.
run_mode "FetchContent offline override (FETCHCONTENT_SOURCE_DIR_PSD_CORE)" \
    fetchcontent "$run_dir/consumer-fetchcontent-override" "" \
    "-DPSD_CORE_GIT_REPOSITORY=$(native_path "$root")" \
    "-DPSD_CORE_GIT_TAG=$git_tag" \
    "-DPSD_CORE_GIT_SHALLOW=$git_shallow" \
    "-DFETCHCONTENT_SOURCE_DIR_PSD_CORE=$(native_path "$snapshot")"

# ------------------------------------------------- 3. find_package
echo
echo "== building an install prefix =="
install_build="$run_dir/install-build"
install_prefix="$run_dir/prefix"
install_prefix_native=$(native_path "$install_prefix")
cmake_run -S "$(native_path "$root")" -B "$(native_path "$install_build")" \
    "${generator_args[@]}" "${common_flags[@]}" -DCMAKE_PREFIX_PATH= \
    "-DCMAKE_INSTALL_PREFIX=$install_prefix_native" \
    -DPSD_CORE_BUILD_TESTS=OFF -DPSD_CORE_BUILD_TOOLS=OFF
cmake_run --build "$(native_path "$install_build")" --config "$build_type" --parallel 4
cmake_run --install "$(native_path "$install_build")" \
    --prefix "$install_prefix_native" --config "$build_type"

for required in \
    include/psd/psd.h \
    "lib/cmake/psd-core/psd-coreConfig.cmake" \
    "lib/cmake/psd-core/psd-coreConfigVersion.cmake"; do
    [[ -e "$install_prefix/$required" ]] || fail "install prefix is missing $required"
done
docdir=$(find "$install_prefix/share/doc" -mindepth 1 -maxdepth 1 -type d | head -n 1)
[[ -n "$docdir" && -f "$docdir/LICENSE" && -f "$docdir/README.md" ]] ||
    fail "LICENSE and README.md were not installed under share/doc"
pass "install tree has headers, package config, LICENSE, and README"

zip_config="$install_prefix/lib/cmake/psd-core/psd-coreConfig.cmake"
install_zip_state=$(grep '^PSD_CORE_ZIP_ENABLED:INTERNAL=' \
    "$install_build/CMakeCache.txt" | cut -d= -f2)
install_zlib_provider=$(grep '^PSD_CORE_ZLIB_PROVIDER:INTERNAL=' \
    "$install_build/CMakeCache.txt" | cut -d= -f2)
if [[ "$install_zip_state" == "ON" ]]; then
    grep -q -F 'set(PSD_CORE_ZIP_ENABLED ON)' "$zip_config" ||
        fail "the package config does not match the ZIP-enabled build"
    if [[ "$install_zlib_provider" == "system" ]]; then
        grep -q -F 'if("system" STREQUAL "system")' "$zip_config" ||
            fail "the system-zlib package config does not request zlib"
    elif grep -q -F 'if("system" STREQUAL "system")' "$zip_config"; then
        fail "the bundled-zlib package config requests a system zlib"
    fi
    pass "ZIP build's package config matches its zlib source ($install_zlib_provider)"
else
    grep -q -F 'set(PSD_CORE_ZIP_ENABLED OFF)' "$zip_config" ||
        fail "the package config does not match the no-zlib build"
    if grep -q -F 'if("system" STREQUAL "system")' "$zip_config"; then
        fail "the no-zlib package config requests zlib"
    fi
    pass "no-zlib package config (zlib was not available on this machine)"
fi

# No absolute path back to the source or build tree may leak into the
# installed package metadata or documentation.
leaks=$(grep -R -F -l -e "$root" -e "$run_dir" "$install_prefix/include" \
    "$install_prefix/lib/cmake" "$install_prefix/share/doc" 2>/dev/null || true)
if [[ -n "$leaks" ]]; then
    echo "$leaks" >&2
    fail "the install tree contains absolute paths from the build environment"
fi
pass "install tree contains no absolute build or source paths"

run_mode "find_package against a temporary prefix" \
    find_package "$run_dir/consumer-find-package" "$install_prefix_native" \
    "-DPSD_CONSUMER_EXPECT_PACKAGE_PREFIX=$install_prefix_native"

# ------------------------------------------------- 4. no zlib
echo
echo "== no zlib =="
nozip_flags=(-DPSD_CORE_ENABLE_ZIP=OFF -DCMAKE_DISABLE_FIND_PACKAGE_ZLIB=ON)

run_mode "no-zlib build + add_subdirectory" \
    snapshot "$run_dir/consumer-nozip" "" \
    "-DPSD_CORE_SOURCE_DIR=$(native_path "$snapshot")" \
    "${nozip_flags[@]}" -DPSD_CONSUMER_EXPECT_ZIP=OFF

if [[ "$(uname -s)" == "Linux" ]] && command -v ldd >/dev/null 2>&1; then
    consumer_exe=$(find "$run_dir/consumer-nozip" -type f -name psd-consumer -print -quit)
    [[ -n "$consumer_exe" ]] || fail "no-zlib consumer executable was not built"
    if ldd "$consumer_exe" | grep -q 'libz\.'; then
        ldd "$consumer_exe" >&2
        fail "the no-zlib consumer still links libz"
    fi
    pass "no-zlib consumer does not link libz"
fi

echo
echo "== no-zlib install prefix =="
nozip_install_build="$run_dir/install-build-nozip"
nozip_prefix="$run_dir/prefix-nozip"
nozip_prefix_native=$(native_path "$nozip_prefix")
cmake_run -S "$(native_path "$root")" -B "$(native_path "$nozip_install_build")" \
    "${generator_args[@]}" "${common_flags[@]}" -DCMAKE_PREFIX_PATH= \
    "-DCMAKE_INSTALL_PREFIX=$nozip_prefix_native" \
    -DPSD_CORE_BUILD_TESTS=OFF -DPSD_CORE_BUILD_TOOLS=OFF "${nozip_flags[@]}"
cmake_run --build "$(native_path "$nozip_install_build")" --config "$build_type" --parallel 4
cmake_run --install "$(native_path "$nozip_install_build")" \
    --prefix "$nozip_prefix_native" --config "$build_type"

nozip_config="$nozip_prefix/lib/cmake/psd-core/psd-coreConfig.cmake"
grep -q -F 'set(PSD_CORE_ZIP_ENABLED OFF)' "$nozip_config" ||
    fail "the no-zlib package config does not record PSD_CORE_ZIP_ENABLED OFF"
if grep -q -F 'if("system" STREQUAL "system")' "$nozip_config"; then
    fail "the no-zlib package config still requests zlib"
fi
pass "no-zlib package config has no zlib dependency"

run_mode "no-zlib find_package (zlib disabled for the consumer)" \
    find_package "$run_dir/consumer-nozip-find-package" "$nozip_prefix_native" \
    -DCMAKE_DISABLE_FIND_PACKAGE_ZLIB=ON -DPSD_CONSUMER_EXPECT_ZIP=OFF \
    "-DPSD_CONSUMER_EXPECT_PACKAGE_PREFIX=$nozip_prefix_native"

# ------------------------------------------------- 5. shared library
if [[ $run_shared -eq 1 ]]; then
    echo
    echo "== shared library =="
    shared_build="$run_dir/install-build-shared"
    shared_prefix="$run_dir/prefix-shared"
    shared_prefix_native=$(native_path "$shared_prefix")
    cmake_run -S "$(native_path "$root")" -B "$(native_path "$shared_build")" \
        "${generator_args[@]}" "${common_flags[@]}" -DCMAKE_PREFIX_PATH= \
        "-DCMAKE_INSTALL_PREFIX=$shared_prefix_native" \
        -DBUILD_SHARED_LIBS=ON \
        -DPSD_CORE_BUILD_TESTS=OFF -DPSD_CORE_BUILD_TOOLS=OFF
    cmake_run --build "$(native_path "$shared_build")" --config "$build_type" --parallel 4
    cmake_run --install "$(native_path "$shared_build")" \
        --prefix "$shared_prefix_native" --config "$build_type"

    case "$(uname -s)" in
        Linux)
            [[ -f "$shared_prefix/lib/libpsd-core.so.0.1.0" ]] ||
                fail "shared install is missing libpsd-core.so.0.1.0"
            [[ -L "$shared_prefix/lib/libpsd-core.so.0" ]] ||
                fail "shared install is missing the SOVERSION symlink libpsd-core.so.0"
            [[ -L "$shared_prefix/lib/libpsd-core.so" ]] ||
                fail "shared install is missing the linker symlink libpsd-core.so"
            runtime_dir="$shared_prefix/lib"
            runtime_env=(LD_LIBRARY_PATH="$runtime_dir")
            ;;
        Darwin)
            [[ -f "$shared_prefix/lib/libpsd-core.0.1.0.dylib" ]] ||
                fail "shared install is missing libpsd-core.0.1.0.dylib"
            [[ -L "$shared_prefix/lib/libpsd-core.0.dylib" ]] ||
                fail "shared install is missing the SOVERSION symlink libpsd-core.0.dylib"
            runtime_dir="$shared_prefix/lib"
            runtime_env=(DYLD_LIBRARY_PATH="$runtime_dir")
            ;;
        *)
            find "$shared_prefix" -mindepth 1 -maxdepth 3 >&2
            runtime_dir="$shared_prefix/bin"
            runtime_env=(PATH="$runtime_dir:$PATH")
            ;;
    esac
    pass "shared install carries VERSION/SOVERSION names"

    echo
    echo "== shared find_package =="
    shared_consumer="$run_dir/consumer-shared"
    cmake_run -S "$(native_path "$root/examples/consumer")" \
        -B "$(native_path "$shared_consumer")" "${generator_args[@]}" \
        "${common_flags[@]}" -DPSD_CONSUMER_MODE=find_package \
        "-DCMAKE_PREFIX_PATH=$shared_prefix_native" \
        "-DPSD_CONSUMER_EXPECT_PACKAGE_PREFIX=$shared_prefix_native"
    cmake_run --build "$(native_path "$shared_consumer")" --config "$build_type" --parallel 4
    env "${runtime_env[@]}" ctest --test-dir "$(native_path "$shared_consumer")" \
        -C "$build_type" --output-on-failure
    mode_builds+=("shared find_package")
fi

# ------------------------------------------------------------- optional zlib
if [[ $fetch_zlib -eq 1 ]]; then
    echo
    echo "== pinned zlib fallback =="
    run_mode "PSD_CORE_FETCH_ZLIB=ON (network) + add_subdirectory" \
        snapshot "$run_dir/consumer-fetch-zlib" "" \
        "-DPSD_CORE_SOURCE_DIR=$(native_path "$snapshot")" \
        -DPSD_CORE_FETCH_ZLIB=ON -DCMAKE_DISABLE_FIND_PACKAGE_ZLIB=ON \
        -DPSD_CONSUMER_EXPECT_ZIP=ON
fi

echo
echo "== summary =="
for label in "${mode_builds[@]}"; do
    echo "  ok: $label"
done
pass "clean-consumer acceptance test (${#mode_builds[@]} builds, no installed psd-core)"
