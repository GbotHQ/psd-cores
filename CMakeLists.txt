# SPDX-License-Identifier: BSD-2-Clause
cmake_minimum_required(VERSION 3.20)

project(psd-core
    VERSION 0.2.0
    DESCRIPTION "Neutral PSD/PSB reader and writer"
    LANGUAGES CXX)

# psd-core is consumed from source (add_subdirectory or FetchContent) as often
# as from an installed package. "Embedded" means another project added this
# directory: install rules, the warning policy, ccache, testing and every
# option below must then stay local to psd-core and must not change the
# parent's build.
if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    set(PSD_CORE_TOP_LEVEL ON)
else()
    set(PSD_CORE_TOP_LEVEL OFF)
endif()

# A standalone checkout uses ccache when it is installed; a checkout without
# ccache builds normally. An embedding parent's launcher is never replaced.
if(PSD_CORE_TOP_LEVEL AND NOT DEFINED CMAKE_CXX_COMPILER_LAUNCHER)
    find_program(PSD_CORE_CCACHE_PROGRAM ccache)
    if(PSD_CORE_CCACHE_PROGRAM)
        set(CMAKE_CXX_COMPILER_LAUNCHER "${PSD_CORE_CCACHE_PROGRAM}")
        set(CMAKE_C_COMPILER_LAUNCHER "${PSD_CORE_CCACHE_PROGRAM}")
    endif()
endif()

option(PSD_CORE_BUILD_TESTS "Build psd-core tests" ${PSD_CORE_TOP_LEVEL})
option(PSD_CORE_BUILD_TOOLS "Build psd-core development tools" ${PSD_CORE_TOP_LEVEL})
option(PSD_CORE_BUILD_FUZZERS "Build libFuzzer targets (Clang only)" OFF)
option(PSD_CORE_WARNINGS_AS_ERRORS "Treat psd-core warnings as errors" ${PSD_CORE_TOP_LEVEL})
option(PSD_CORE_INSTALL
    "Generate install rules (default: standalone builds only)"
    ${PSD_CORE_TOP_LEVEL})
option(PSD_CORE_ENABLE_ZIP
    "Decode ZIP-compressed channels (requires zlib or PSD_CORE_FETCH_ZLIB)"
    ON)
option(PSD_CORE_FETCH_ZLIB
    "Build a pinned zlib from source when the system has none"
    OFF)

# Static is the default so an application embeds one self-contained archive.
# A shared build is supported for packagers; when psd-core is embedded the
# parent project's BUILD_SHARED_LIBS decides.
if(PSD_CORE_TOP_LEVEL)
    option(BUILD_SHARED_LIBS "Build shared libraries" OFF)
endif()

# ZIP (deflate) channel decoding is the only part of psd-core that needs a
# third-party library. It is optional so a contributor without zlib (stock
# Windows, a minimal container) can still build raw and RLE support:
#
#   PSD_CORE_ENABLE_ZIP=ON (default)  use the system zlib when it is found
#   PSD_CORE_FETCH_ZLIB=ON            build a pinned zlib when the system has none
#   PSD_CORE_ENABLE_ZIP=OFF           no zlib dependency at all
#
# When no zlib is available the configure step says so, and reading a
# ZIP-compressed channel then fails with ErrorCode::UnsupportedFeature and a
# message naming PSD_CORE_ENABLE_ZIP. The result is recorded in the
# PSD_CORE_ZIP_ENABLED cache variable (and in the installed package config).
set(PSD_CORE_ZIP_ENABLED OFF)
set(PSD_CORE_ZLIB_PROVIDER none)
if(PSD_CORE_ENABLE_ZIP)
    find_package(ZLIB QUIET)
    if(ZLIB_FOUND)
        set(PSD_CORE_ZIP_ENABLED ON)
        set(PSD_CORE_ZLIB_PROVIDER system)
    elseif(PSD_CORE_FETCH_ZLIB)
        # zlib 1.3.1's CMakeLists installs zlib and enables testing in the
        # including project, which would pollute a psd-core install and an
        # embedding project's test tree. Fetch only the sources and build the
        # handful of objects inflate needs as a private object library.
        include(FetchContent)
        enable_language(C)
        # CMP0135 (extraction timestamps) only exists from CMake 3.24; the
        # project still supports 3.20, so set it when available rather than
        # passing the newer DOWNLOAD_EXTRACT_TIMESTAMP keyword to old CMake.
        if(POLICY CMP0135)
            cmake_policy(SET CMP0135 NEW)
        endif()
        FetchContent_Declare(psd-core-zlib
            URL https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz
            URL_HASH SHA256=9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23
            SOURCE_SUBDIR psd-core-do-not-configure)
        FetchContent_MakeAvailable(psd-core-zlib)
        add_library(psd-core-zlib OBJECT
            ${psd-core-zlib_SOURCE_DIR}/adler32.c
            ${psd-core-zlib_SOURCE_DIR}/crc32.c
            ${psd-core-zlib_SOURCE_DIR}/inffast.c
            ${psd-core-zlib_SOURCE_DIR}/inflate.c
            ${psd-core-zlib_SOURCE_DIR}/inftrees.c
            ${psd-core-zlib_SOURCE_DIR}/zutil.c)
        target_include_directories(psd-core-zlib PRIVATE
            ${psd-core-zlib_SOURCE_DIR})
        # Z_PREFIX renames zlib's symbols to z_* so a process that also links a
        # system zlib cannot end up with two different inflate implementations
        # under the same name; hidden visibility covers ELF platforms.
        target_compile_definitions(psd-core-zlib PRIVATE Z_PREFIX)
        set_target_properties(psd-core-zlib PROPERTIES
            C_VISIBILITY_PRESET hidden
            POSITION_INDEPENDENT_CODE ON)
        set(PSD_CORE_ZIP_ENABLED ON)
        set(PSD_CORE_ZLIB_PROVIDER bundled)
    else()
        message(WARNING
            "psd-core: zlib was not found, so ZIP channel decoding is "
            "disabled. Raw and RLE channels still decode; a ZIP-compressed "
            "channel fails with UnsupportedFeature. Install zlib, pass "
            "-DPSD_CORE_FETCH_ZLIB=ON to build a pinned zlib, or pass "
            "-DPSD_CORE_ENABLE_ZIP=OFF to accept this explicitly.")
    endif()
else()
    message(STATUS
        "psd-core: ZIP channel decoding disabled (PSD_CORE_ENABLE_ZIP=OFF)")
endif()
if(PSD_CORE_ZIP_ENABLED)
    set(PSD_CORE_ZIP_DEFINE 1)
    if(PSD_CORE_ZLIB_PROVIDER STREQUAL "system")
        message(STATUS
            "psd-core: ZIP channel decoding enabled (system zlib "
            "${ZLIB_VERSION_STRING})")
    else()
        message(STATUS
            "psd-core: ZIP channel decoding enabled (bundled zlib 1.3.1)")
    endif()
else()
    set(PSD_CORE_ZIP_DEFINE 0)
endif()
set(PSD_CORE_ZIP_ENABLED ${PSD_CORE_ZIP_ENABLED} CACHE INTERNAL
    "Whether ZIP channel decoding was compiled in")
set(PSD_CORE_ZLIB_PROVIDER ${PSD_CORE_ZLIB_PROVIDER} CACHE INTERNAL
    "zlib source: system, bundled, or none")

set(PSD_CORE_SOURCES
    src/model/model.cpp
    src/model/text.cpp
    src/codecs/channel_codec.cpp
    src/reader/reader.cpp
    src/writer/writer.cpp)
if(PSD_CORE_ZIP_ENABLED)
    list(APPEND PSD_CORE_SOURCES src/codecs/zip_codec.cpp)
endif()

add_library(psd-core ${PSD_CORE_SOURCES})
add_library(psd-core::psd-core ALIAS psd-core)

target_compile_features(psd-core PUBLIC cxx_std_20)
target_compile_definitions(psd-core PRIVATE
    PSD_CORE_HAS_ZIP=${PSD_CORE_ZIP_DEFINE})

# ZIP (deflate) channels use zlib. For a system zlib it is linked privately,
# but a static psd-core still propagates the link dependency to consumers, so
# the installed package config calls find_dependency(ZLIB). A bundled zlib is
# compiled into psd-core, so consumers need nothing.
if(PSD_CORE_ZLIB_PROVIDER STREQUAL "system")
    target_link_libraries(psd-core PRIVATE ZLIB::ZLIB)
elseif(PSD_CORE_ZLIB_PROVIDER STREQUAL "bundled")
    target_sources(psd-core PRIVATE $<TARGET_OBJECTS:psd-core-zlib>)
    target_include_directories(psd-core PRIVATE ${psd-core-zlib_SOURCE_DIR})
    target_compile_definitions(psd-core PRIVATE Z_PREFIX)
endif()

set_target_properties(psd-core PROPERTIES
    CXX_EXTENSIONS OFF
    OUTPUT_NAME psd-core
    POSITION_INDEPENDENT_CODE ON
    # A shared psd-core on Windows has no explicit dllexport annotations; the
    # property only takes effect for shared/MODULE targets and exports the
    # symbols for the import library.
    WINDOWS_EXPORT_ALL_SYMBOLS ON)

get_target_property(PSD_CORE_TARGET_TYPE psd-core TYPE)
if(PSD_CORE_TARGET_TYPE STREQUAL "SHARED_LIBRARY")
    set_target_properties(psd-core PROPERTIES
        VERSION ${PROJECT_VERSION}
        SOVERSION ${PROJECT_VERSION_MAJOR})
endif()

target_include_directories(psd-core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src)

function(psd_core_enable_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4)
        if(PSD_CORE_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Wshadow
            -Wnon-virtual-dtor
            -Wcast-align
            -Wnull-dereference
            -Woverloaded-virtual)
        if(PSD_CORE_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()

psd_core_enable_warnings(psd-core)

if(PSD_CORE_BUILD_FUZZERS)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR
            "PSD_CORE_BUILD_FUZZERS requires Clang (libFuzzer runtime)")
    endif()
    set(PSD_CORE_FUZZ_COMPILE_OPTIONS
        -fsanitize=address,undefined,fuzzer-no-link
        -fno-sanitize-recover=all
        -fno-omit-frame-pointer
        -g)
    target_compile_options(psd-core PRIVATE ${PSD_CORE_FUZZ_COMPILE_OPTIONS})
    target_link_options(psd-core INTERFACE -fsanitize=address,undefined)
endif()

if(PSD_CORE_BUILD_TOOLS)
    add_executable(psd-core-validate tools/psd-validate.cpp)
    target_link_libraries(psd-core-validate PRIVATE psd-core)
    target_compile_features(psd-core-validate PRIVATE cxx_std_20)
    target_include_directories(psd-core-validate PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/fuzz)
    psd_core_enable_warnings(psd-core-validate)

    add_executable(psd-core-bench tools/psd-bench.cpp)
    target_link_libraries(psd-core-bench PRIVATE psd-core)
    target_compile_features(psd-core-bench PRIVATE cxx_std_20)
    psd_core_enable_warnings(psd-core-bench)
endif()

if(PSD_CORE_BUILD_TESTS)
    # enable_testing() defines BUILD_TESTING/CTest behaviour for the whole
    # project, so only a standalone build does it. An embedding project that
    # turned tests on already has its own testing enabled at its root.
    if(PSD_CORE_TOP_LEVEL)
        enable_testing()
    endif()
    add_executable(psd-core-tests
        tests/test_main.cpp
        tests/test_model.cpp
        tests/test_reader_structure.cpp
        tests/test_reader_pixels.cpp
        tests/test_reader_errors.cpp
        tests/test_fuzz_regressions.cpp
        tests/test_zip.cpp
        tests/test_color_modes.cpp
        tests/test_ae_parity.cpp
        tests/test_writer.cpp
        tests/test_writer_breadth.cpp
        tests/test_writer_roundtrip.cpp)
    target_link_libraries(psd-core-tests PRIVATE psd-core)
    target_compile_features(psd-core-tests PRIVATE cxx_std_20)
    target_compile_definitions(psd-core-tests PRIVATE
        PSD_TEST_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
        PSD_TEST_EXPECTED_VERSION="${PROJECT_VERSION}"
        PSD_CORE_HAS_ZIP=${PSD_CORE_ZIP_DEFINE})
    psd_core_enable_warnings(psd-core-tests)
    add_test(NAME psd-core-tests COMMAND psd-core-tests)
endif()

if(PSD_CORE_BUILD_FUZZERS)
    foreach(fuzz_target reader writer)
        add_executable(psd-fuzz-${fuzz_target}
            fuzz/fuzz_${fuzz_target}.cpp)
        target_link_libraries(psd-fuzz-${fuzz_target} PRIVATE psd-core)
        target_compile_features(psd-fuzz-${fuzz_target} PRIVATE cxx_std_20)
        target_include_directories(psd-fuzz-${fuzz_target} PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}
            ${CMAKE_CURRENT_SOURCE_DIR}/fuzz)
        target_compile_definitions(psd-fuzz-${fuzz_target} PRIVATE
            PSD_CORE_HAS_ZIP=${PSD_CORE_ZIP_DEFINE})
        target_compile_options(psd-fuzz-${fuzz_target} PRIVATE
            -fsanitize=fuzzer,address,undefined
            -fno-sanitize-recover=all
            -fno-omit-frame-pointer
            -g)
        target_link_options(psd-fuzz-${fuzz_target} PRIVATE
            -fsanitize=fuzzer,address,undefined)
        psd_core_enable_warnings(psd-fuzz-${fuzz_target})
    endforeach()
endif()

# Everything below writes into the install tree. An embedded psd-core is a
# build dependency, not something the parent asked to install, so these rules
# exist only for a standalone build or an explicit PSD_CORE_INSTALL=ON.
if(PSD_CORE_INSTALL)
    include(GNUInstallDirs)
    include(CMakePackageConfigHelpers)

    target_include_directories(psd-core INTERFACE
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)

    install(TARGETS psd-core
        EXPORT psd-coreTargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
        INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

    install(DIRECTORY include/psd
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

    install(FILES LICENSE README.md
        DESTINATION ${CMAKE_INSTALL_DOCDIR})

    set(PSD_CORE_INSTALL_CMAKEDIR
        "${CMAKE_INSTALL_LIBDIR}/cmake/psd-core"
        CACHE STRING "Install directory for psd-core CMake package files")

    install(EXPORT psd-coreTargets
        FILE psd-coreTargets.cmake
        NAMESPACE psd-core::
        DESTINATION ${PSD_CORE_INSTALL_CMAKEDIR})

    configure_package_config_file(
        cmake/psd-coreConfig.cmake.in
        ${CMAKE_CURRENT_BINARY_DIR}/psd-coreConfig.cmake
        INSTALL_DESTINATION ${PSD_CORE_INSTALL_CMAKEDIR})

    write_basic_package_version_file(
        ${CMAKE_CURRENT_BINARY_DIR}/psd-coreConfigVersion.cmake
        VERSION ${PROJECT_VERSION}
        COMPATIBILITY SameMinorVersion)

    install(FILES
        ${CMAKE_CURRENT_BINARY_DIR}/psd-coreConfig.cmake
        ${CMAKE_CURRENT_BINARY_DIR}/psd-coreConfigVersion.cmake
        DESTINATION ${PSD_CORE_INSTALL_CMAKEDIR})
endif()
