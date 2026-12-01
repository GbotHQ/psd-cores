#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
#
# Bounded libFuzzer campaign over the fixture corpus, generated structural
# seeds, and mutations. Builds the sanitizer-instrumented fuzz targets through
# heavygate when it is available, then runs the reader and writer targets.
#
#   MEMGATE_NO_ULIMIT=1 heavygate --profile -- fuzz/run_campaign.sh
#
# Run the campaign inside the gated exclusive lane. ASan reserves a very large
# virtual shadow region, so the process needs MEMGATE_NO_ULIMIT=1 (memgate
# documents this for sanitizers); the systemd scope still caps resident memory.
#
# Defaults: 60 seconds per target, one worker, work files under build-fuzz/.
# PSD_FUZZ_SECONDS and PSD_FUZZ_JOBS override the time and worker count.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build="${PSD_FUZZ_BUILD_DIR:-$root/build-fuzz}"
seconds="${PSD_FUZZ_SECONDS:-60}"
jobs="${PSD_FUZZ_JOBS:-1}"
work="${PSD_FUZZ_WORK_DIR:-$build/fuzz-work}"
max_len="${PSD_FUZZ_MAX_LEN:-262144}"
# This sandbox reports a cgroup-inflated RSS to sanitizer_common, so the RSS
# limit fires immediately. The per-allocation malloc limit still catches
# runaway allocations; a normal host can set PSD_FUZZ_RSS_LIMIT_MB=2048.
rss_limit="${PSD_FUZZ_RSS_LIMIT_MB:-0}"
malloc_limit="${PSD_FUZZ_MALLOC_LIMIT_MB:-512}"

cmake -S "$root" -B "$build" -G Ninja \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DPSD_CORE_BUILD_TESTS=OFF \
    -DPSD_CORE_BUILD_TOOLS=OFF \
    -DPSD_CORE_BUILD_FUZZERS=ON \
    -DCMAKE_C_COMPILER=clang \
    -DCMAKE_CXX_COMPILER=clang++ >/dev/null

# Nested heavygate with flags is not safe inside an outer gated job (the inner
# call would wait for the outer job's exclusive marker), so build directly when
# the campaign already runs under heavygate and use the build lane otherwise.
if [[ "${HEAVYGATE_HELD:-0}" == "1" ]]; then
    cmake --build "$build" -j8
elif command -v heavygate >/dev/null 2>&1; then
    heavygate --build -- cmake --build "$build" -j8
else
    cmake --build "$build" -j8
fi

mkdir -p "$work/seeds"
python3 "$root/fuzz/generate_seeds.py" "$work/seeds"

for target in reader writer; do
    corpus="$work/corpus-$target"
    artifacts="$work/artifacts-$target"
    mkdir -p "$corpus" "$artifacts"
    find "$root/tests/fixtures" -maxdepth 1 -type f \
        \( -name '*.psd' -o -name '*.psb' \) -exec cp -n {} "$corpus" \;
    cp -n "$root/tests/fixtures/fuzz/"*.psd "$corpus"/
    cp -n "$work/seeds/"*.psd "$corpus"/

    echo "== psd-fuzz-$target: ${seconds}s, jobs=${jobs}, corpus=$(find "$corpus" -type f | wc -l) files"
    job_options=()
    if [ "$jobs" -gt 1 ]; then
        job_options=(-jobs="$jobs" -workers="$jobs")
    fi
    "$build/psd-fuzz-$target" \
        -dict="$root/fuzz/psd.dict" \
        -max_total_time="$seconds" \
        -max_len="$max_len" \
        -timeout=10 \
        -rss_limit_mb="$rss_limit" \
        -malloc_limit_mb="$malloc_limit" \
        -print_final_stats=1 \
        "${job_options[@]}" \
        -artifact_prefix="$artifacts/" \
        "$corpus"
    echo "   artifacts: $(find "$artifacts" -type f | wc -l)"
done

echo "campaign complete; crash/hang inputs (if any) are under $work/artifacts-*"
