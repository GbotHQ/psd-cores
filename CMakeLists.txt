# SPDX-License-Identifier: BSD-2-Clause
cmake_minimum_required(VERSION 3.20)

project(psd-core
    VERSION 0.1.0
    DESCRIPTION "Neutral PSD/PSB reader and writer"
    LANGUAGES CXX)

# Optional local compile cache. Isolated agent build trees and repeated clean
# builds reuse identical translation units; a checkout without ccache builds
# normally.
find_program(CCACHE_PROGRAM ccache)
if(CCACHE_PROGRAM)
    set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
    set(CMAKE_C_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
endif()

if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    set(PSD_CORE_TOP_LEVEL ON)
else()
    set(PSD_CORE_TOP_LEVEL OFF)
endif()

option(PSD_CORE_BUILD_TESTS "Build psd-core tests" ${PSD_CORE_TOP_LEVEL})
option(PSD_CORE_WARNINGS_AS_ERRORS "Treat psd-core warnings as errors" ${PSD_CORE_TOP_LEVEL})

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

add_library(psd-core
    src/model/model.cpp
    src/model/text.cpp
    src/codecs/channel_codec.cpp
    src/reader/reader.cpp
    src/writer/writer.cpp)
add_library(psd-core::psd-core ALIAS psd-core)

target_compile_features(psd-core PUBLIC cxx_std_20)
set_target_properties(psd-core PROPERTIES
    CXX_EXTENSIONS OFF
    OUTPUT_NAME psd-core
    POSITION_INDEPENDENT_CODE ON)

target_include_directories(psd-core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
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

if(PSD_CORE_BUILD_TESTS)
    enable_testing()
    add_executable(psd-core-tests
        tests/test_main.cpp
        tests/test_model.cpp
        tests/test_reader_structure.cpp
        tests/test_reader_pixels.cpp
        tests/test_reader_errors.cpp
        tests/test_writer.cpp
        tests/test_writer_roundtrip.cpp)
    target_link_libraries(psd-core-tests PRIVATE psd-core)
    target_compile_features(psd-core-tests PRIVATE cxx_std_20)
    target_compile_definitions(psd-core-tests PRIVATE
        PSD_TEST_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    psd_core_enable_warnings(psd-core-tests)
    add_test(NAME psd-core-tests COMMAND psd-core-tests)
endif()

install(TARGETS psd-core
    EXPORT psd-coreTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

install(DIRECTORY include/psd
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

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
