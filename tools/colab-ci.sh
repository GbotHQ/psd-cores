#!/usr/bin/env bash
# Offload psd-cores' CPU build/tests to a Google Colab CPU VM.
#
# Verified 2026-12-01 on the default CPU runtime: 2 vCPU, 13 GiB RAM,
# Ubuntu 24.04, GCC 13, CMake 3.31. No Qt/Vulkan is needed for psd-cores.
#
#   tools/colab-ci.sh                 # build + run the full test binary
#   COLAB_SESSION=psd-ci tools/colab-ci.sh
#
# The script creates (or reuses) one session, uploads a source tarball, builds
# with Unix Makefiles, runs ctest, prints the tail, and stops the session.
# It is intentionally not part of the normal local test run; use it when the
# heavygate queue is saturated or when you do not want to spend local CPU on
# psd-cores.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
session="${COLAB_SESSION:-psd-core-ci}"
tarball="$(mktemp -t psd-cores-src.XXXXXX.tgz)"
trap 'rm -f "$tarball"' EXIT

echo "== packaging psd-cores source"
tar --exclude='./build*' --exclude='./.git' -czf "$tarball" -C "$root" .

if ! colab sessions 2>/dev/null | grep -q "\[$session\]"; then
    echo "== creating Colab CPU session $session"
    colab new -s "$session"
fi

echo "== uploading $(du -h "$tarball" | cut -f1) source"
colab upload -s "$session" "$tarball" /content/psd-cores-src.tgz

echo "== remote build + test"
colab ssh -s "$session" -- 'set -e; cd /content; rm -rf psd-cores; mkdir psd-cores; tar -xzf psd-cores-src.tgz -C psd-cores; cmake -S psd-cores -B psd-cores/build -DCMAKE_BUILD_TYPE=Release -DPSD_CORE_BUILD_TESTS=ON -DPSD_CORE_WARNINGS_AS_ERRORS=OFF >/tmp/cfg.log 2>&1 || { tail -40 /tmp/cfg.log; exit 1; }; cmake --build psd-cores/build -j2 >/tmp/build.log 2>&1 || { tail -60 /tmp/build.log; exit 1; }; ctest --test-dir psd-cores/build -j2 --output-on-failure >/tmp/test.log 2>&1; rc=$?; tail -30 /tmp/test.log; exit $rc'

echo "== stopping Colab session"
colab stop -s "$session" >/dev/null || true
