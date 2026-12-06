# SPDX-License-Identifier: BSD-2-Clause
#
# psd-core's test suite: one Catch2 binary, one ctest entry per TEST_CASE.
#
# Catch2 is a test-only, PRIVATE dependency. psd-core itself stays Qt-free and
# framework-free; the installed package and an embedding project never see
# Catch2 (an embedded psd-core has PSD_CORE_BUILD_TESTS=OFF by default, and
# examples/consumer forbids turning it on).
#
# Registration is split into three catch_discover_tests() calls so each label
# gets its own TIMEOUT (R11: 2x the budget for its group) while still producing
# one ctest entry per TEST_CASE, runnable in parallel with `ctest -j` and
# filterable with `ctest -L`. A case must carry exactly one of the three label
# tags; the configure step below rejects an untagged one instead of silently
# leaving it unregistered.

find_package(Catch2 3 CONFIG QUIET)
if(NOT Catch2_FOUND)
    message(FATAL_ERROR
        "psd-core: the test suite needs the Catch2 v3 CMake package and it was "
        "not found (find_package(Catch2 3 CONFIG)). Install it "
        "(Debian/Ubuntu: 'apt install catch2 libcatch2-dev'; macOS: "
        "'brew install catch2'), or configure with "
        "-DPSD_CORE_BUILD_TESTS=OFF to build the library alone.")
endif()
message(STATUS "psd-core: tests use Catch2 ${Catch2_VERSION}")

set(PSD_TEST_SOURCES
    test_model.cpp
    test_reader_structure.cpp
    test_reader_pixels.cpp
    test_reader_errors.cpp
    test_fuzz_regressions.cpp
    test_zip.cpp
    test_color_modes.cpp
    test_ae_parity.cpp
    test_writer.cpp
    test_writer_breadth.cpp
    test_writer_roundtrip.cpp)

add_executable(psd-core-tests ${PSD_TEST_SOURCES})
target_link_libraries(psd-core-tests PRIVATE
    psd-core
    Catch2::Catch2WithMain)
target_compile_features(psd-core-tests PRIVATE cxx_std_20)
target_compile_definitions(psd-core-tests PRIVATE
    PSD_TEST_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
    PSD_TEST_EXPECTED_VERSION="${PROJECT_VERSION}"
    PSD_CORE_HAS_ZIP=${PSD_CORE_ZIP_DEFINE})
psd_core_enable_warnings(psd-core-tests)

# Every TEST_CASE must name its group in the tag list, or it would be missing
# from all three discovery calls below and from the suite without a word.
foreach(test_source IN LISTS PSD_TEST_SOURCES)
    file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/${test_source}" test_case_lines
        REGEX "^TEST_CASE\\(")
    foreach(test_case_line IN LISTS test_case_lines)
        if(NOT test_case_line MATCHES "\\[(unit|fuzz|parity)\\]")
            message(FATAL_ERROR
                "psd-core: ${test_source}: this TEST_CASE has no label tag "
                "([unit], [fuzz], or [parity]); keep the declaration on one "
                "line so the check can see it:\n  ${test_case_line}")
        endif()
    endforeach()
endforeach()

include(Catch)

# unit: the library's behavioural contracts. Measured well under 2 s for the
# whole binary, so a single case gets 2x the per-binary budget.
catch_discover_tests(psd-core-tests
    TEST_SPEC "[unit]"
    TEST_LIST psd_core_unit_tests
    PROPERTIES LABELS unit TIMEOUT 4)

# fuzz: regression inputs from the libFuzzer targets. Parsing cost is bounded by
# the input, not by a corpus, so the decode budget applies: 10 s, 2x is 20 s.
catch_discover_tests(psd-core-tests
    TEST_SPEC "[fuzz]"
    TEST_LIST psd_core_fuzz_tests
    PROPERTIES LABELS fuzz TIMEOUT 20)

# parity: comparisons against psd-tools' independent decode of the fixtures.
catch_discover_tests(psd-core-tests
    TEST_SPEC "[parity]"
    TEST_LIST psd_core_parity_tests
    PROPERTIES LABELS parity TIMEOUT 20)
