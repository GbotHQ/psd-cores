# SPDX-License-Identifier: BSD-2-Clause
#
# Consumer proof for psd-core. tools/test-consumer.sh configures this project
# three ways and then runs the resulting executable:
#
#   snapshot      add_subdirectory() of a vendored source copy
#   fetchcontent  FetchContent from a git repository at a tag/branch
#   find_package  an installed psd-core found through CMAKE_PREFIX_PATH
#
# Each path checks that it built the psd-core it meant to build: a target from
# the vendored/Fetched source, or an imported package under the expected
# prefix. A stray local install cannot satisfy the test silently.
cmake_minimum_required(VERSION 3.20)

project(psd-core-consumer LANGUAGES CXX)

set(PSD_CONSUMER_MODE "snapshot" CACHE STRING
    "How to obtain psd-core: snapshot, fetchcontent, or find_package")
set_property(CACHE PSD_CONSUMER_MODE PROPERTY STRINGS
    snapshot fetchcontent find_package)
set(PSD_CONSUMER_REQUIRED_VERSION "0.1" CACHE STRING
    "find_package version to request")

function(psd_consumer_fail message)
    message(FATAL_ERROR "consumer: ${message}")
endfunction()

if(NOT PSD_CONSUMER_MODE STREQUAL "find_package" AND DEFINED psd-core_DIR)
    psd_consumer_fail(
        "psd-core_DIR is already set to '${psd-core_DIR}'. This test must not "
        "start from a resolved package; clear it and retry.")
endif()

if(PSD_CONSUMER_MODE STREQUAL "snapshot")
    if(NOT PSD_CORE_SOURCE_DIR)
        psd_consumer_fail("snapshot mode needs -DPSD_CORE_SOURCE_DIR=<path>")
    endif()
    add_subdirectory("${PSD_CORE_SOURCE_DIR}"
        "${CMAKE_CURRENT_BINARY_DIR}/_psd-core" EXCLUDE_FROM_ALL)

    get_target_property(_psd_core_source psd-core SOURCE_DIR)
    file(REAL_PATH "${PSD_CORE_SOURCE_DIR}" _expected_source)
    file(REAL_PATH "${_psd_core_source}" _actual_source)
    if(NOT _actual_source STREQUAL _expected_source)
        psd_consumer_fail(
            "target psd-core came from '${_actual_source}', not the vendored "
            "snapshot '${_expected_source}'")
    endif()

elseif(PSD_CONSUMER_MODE STREQUAL "fetchcontent")
    if(NOT PSD_CORE_GIT_REPOSITORY OR NOT PSD_CORE_GIT_TAG)
        psd_consumer_fail(
            "fetchcontent mode needs -DPSD_CORE_GIT_REPOSITORY and "
            "-DPSD_CORE_GIT_TAG")
    endif()
    include(FetchContent)
    # The content name is psd_core (with an underscore) so that the documented
    # offline override is FETCHCONTENT_SOURCE_DIR_PSD_CORE, not a name with a
    # dash in it. The project and target names inside are still psd-core.
    FetchContent_Declare(psd_core
        GIT_REPOSITORY "${PSD_CORE_GIT_REPOSITORY}"
        GIT_TAG "${PSD_CORE_GIT_TAG}"
        GIT_SHALLOW "${PSD_CORE_GIT_SHALLOW}")
    # psd-core's defaults already are OFF when embedded; setting them here
    # shows the options an application is expected to pin.
    set(PSD_CORE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(PSD_CORE_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(psd_core)

    get_target_property(_psd_core_source psd-core SOURCE_DIR)
    if(FETCHCONTENT_SOURCE_DIR_PSD_CORE)
        file(REAL_PATH "${FETCHCONTENT_SOURCE_DIR_PSD_CORE}" _expected_source)
    else()
        file(REAL_PATH "${CMAKE_BINARY_DIR}/_deps" _expected_source)
    endif()
    file(REAL_PATH "${_psd_core_source}" _psd_core_source_real)
    string(FIND "${_psd_core_source_real}" "${_expected_source}/" _inside)
    if(NOT _psd_core_source_real STREQUAL _expected_source AND
       NOT _inside EQUAL 0)
        psd_consumer_fail(
            "Fetched target psd-core came from '${_psd_core_source_real}', "
            "outside the expected source location '${_expected_source}'")
    endif()

elseif(PSD_CONSUMER_MODE STREQUAL "find_package")
    if(NOT PSD_CONSUMER_EXPECT_PACKAGE_PREFIX)
        psd_consumer_fail(
            "find_package mode needs "
            "-DPSD_CONSUMER_EXPECT_PACKAGE_PREFIX=<prefix>")
    endif()
    find_package(psd-core ${PSD_CONSUMER_REQUIRED_VERSION} CONFIG REQUIRED)

    file(REAL_PATH "${PSD_CONSUMER_EXPECT_PACKAGE_PREFIX}" _expected_prefix)
    file(REAL_PATH "${psd-core_DIR}" _actual_dir)
    string(FIND "${_actual_dir}" "${_expected_prefix}/" _inside)
    if(NOT _inside EQUAL 0)
        psd_consumer_fail(
            "find_package resolved psd-core from '${_actual_dir}', outside the "
            "expected prefix '${_expected_prefix}'. A local psd-core install "
            "was picked up; this test requires a clean prefix.")
    endif()
    get_target_property(_imported psd-core::psd-core IMPORTED)
    if(NOT _imported)
        psd_consumer_fail("psd-core::psd-core is not an imported package target")
    endif()
    if(NOT DEFINED PSD_CORE_ZIP_ENABLED)
        psd_consumer_fail("the package config did not record PSD_CORE_ZIP_ENABLED")
    endif()

else()
    psd_consumer_fail("unknown PSD_CONSUMER_MODE '${PSD_CONSUMER_MODE}'")
endif()

if(NOT TARGET psd-core::psd-core)
    psd_consumer_fail("psd-core::psd-core is missing after integration")
endif()

# An embedded psd-core must not add its tests, tools, or install rules to the
# parent project. The default when embedded is OFF for both.
if(TARGET psd-core-tests)
    psd_consumer_fail("embedding psd-core added the psd-core-tests target")
endif()
if(TARGET psd-core-validate)
    psd_consumer_fail("embedding psd-core added the psd-core-validate target")
endif()
if(DEFINED CACHE{PSD_CORE_BUILD_TESTS})
    get_property(_psd_tests CACHE PSD_CORE_BUILD_TESTS PROPERTY VALUE)
    if(_psd_tests)
        psd_consumer_fail("PSD_CORE_BUILD_TESTS is ON in an embedded build")
    endif()
endif()

if(DEFINED PSD_CONSUMER_EXPECT_ZIP)
    if(PSD_CONSUMER_EXPECT_ZIP AND NOT PSD_CORE_ZIP_ENABLED)
        psd_consumer_fail("expected ZIP support, but the build has none")
    endif()
    if(NOT PSD_CONSUMER_EXPECT_ZIP AND PSD_CORE_ZIP_ENABLED)
        psd_consumer_fail("expected no ZIP support, but the build has it")
    endif()
endif()

if(PSD_CORE_ZIP_ENABLED)
    set(_psd_consumer_zip 1)
else()
    set(_psd_consumer_zip 0)
endif()

add_executable(psd-consumer main.cpp)
target_link_libraries(psd-consumer PRIVATE psd-core::psd-core)
target_compile_features(psd-consumer PRIVATE cxx_std_20)
target_compile_definitions(psd-consumer PRIVATE
    PSD_CONSUMER_HAS_ZIP=${_psd_consumer_zip})

enable_testing()
add_test(NAME psd-consumer COMMAND psd-consumer)
