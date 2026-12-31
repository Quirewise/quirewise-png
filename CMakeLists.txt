cmake_minimum_required(VERSION 3.21)
project(QuirewisePng VERSION 0.10.0 LANGUAGES C)

# Quirewise PNG: standalone PNG encoder/decoder. Its only dependency is the
# sibling Quirewise::Deflate package, which supplies RFC 1951/1950.

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(CTest)

option(QUIREWISE_PNG_BUILD_SHARED "Build as a shared library" OFF)
option(QUIREWISE_PNG_BUILD_TOOL "Build the pngcmd command line tool" ON)

if(QUIREWISE_PNG_BUILD_SHARED)
    set(QW_LIBRARY_TYPE SHARED)
else()
    set(QW_LIBRARY_TYPE STATIC)
endif()

if(NOT TARGET Quirewise::Deflate)
    if(QUIREWISE_DEFLATE_SOURCE_DIR)
        add_subdirectory("${QUIREWISE_DEFLATE_SOURCE_DIR}"
                         "${CMAKE_CURRENT_BINARY_DIR}/quirewise-deflate")
    else()
        find_package(QuirewiseDeflate CONFIG REQUIRED)
    endif()
endif()

if(NOT TARGET Quirewise::Types)
    if(QUIREWISE_TYPES_SOURCE_DIR)
        add_subdirectory("${QUIREWISE_TYPES_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/quirewise-types")
    else()
        find_package(QuirewiseTypes CONFIG REQUIRED)
    endif()
endif()

add_library(quirewise_png ${QW_LIBRARY_TYPE} src/png_encode.c src/png_decode.c
    src/png_stream.c src/png_apng.c src/png_apng_encode16.c src/png_meta.c
    src/png_encode_generic.c src/png_apng_stream.c
    src/png_apng_encode_ex.c)
add_library(Quirewise::Png ALIAS quirewise_png)
set_target_properties(quirewise_png PROPERTIES
    EXPORT_NAME Png
    OUTPUT_NAME quirewise_png
    POSITION_INDEPENDENT_CODE ON
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)
target_link_libraries(quirewise_png PUBLIC Quirewise::Types)
target_compile_features(quirewise_png PUBLIC c_std_11)
target_include_directories(quirewise_png
    PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(quirewise_png PUBLIC Quirewise::Deflate)
if(MSVC)
    target_compile_options(quirewise_png PRIVATE /W4)
else()
    target_compile_options(quirewise_png PRIVATE -Wall -Wextra -Wpedantic
        -Wshadow -Wstrict-prototypes -Wmissing-prototypes)
endif()

if(QUIREWISE_PNG_BUILD_TOOL)
    add_executable(pngcmd tools/pngtool.c)
    target_compile_features(pngcmd PRIVATE c_std_11)
    target_link_libraries(pngcmd PRIVATE Quirewise::Png)
    if(MSVC)
        target_compile_options(pngcmd PRIVATE /W4)
    else()
        target_compile_options(pngcmd PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    install(TARGETS pngcmd RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

install(TARGETS quirewise_png EXPORT QuirewisePngTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT QuirewisePngTargets
    NAMESPACE Quirewise::
    FILE QuirewisePngTargets.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/QuirewisePng)

configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/QuirewisePngConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewisePngConfig.cmake"
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/QuirewisePng)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewisePngConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewisePngConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewisePngConfigVersion.cmake"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/QuirewisePng)

if(BUILD_TESTING)
    function(qw_png_test name source)
        add_executable(${name} ${source})
        target_compile_features(${name} PRIVATE c_std_11)
        target_link_libraries(${name} PRIVATE Quirewise::Png)
        add_test(NAME ${name} COMMAND ${name})
        set_tests_properties(${name} PROPERTIES
            ENVIRONMENT "QW_PNG_DATA_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/png")
    endfunction()

    qw_png_test(quirewise_png_encode_test tests/png_encode_test.c)
    qw_png_test(quirewise_png_decode_test tests/png_decode_test.c)
    qw_png_test(quirewise_png_codec_test tests/png_codec_test.c)
    qw_png_test(quirewise_png_codec_extra_test tests/png_codec_extra_test.c)
    qw_png_test(quirewise_png_fuzz_smoke tests/png_fuzz_smoke.c)
    qw_png_test(quirewise_png_stream_test tests/png_stream_test.c)
    qw_png_test(quirewise_png_stream_session_test
        tests/png_stream_session_test.c)
    qw_png_test(quirewise_png_stream_interlaced_test
        tests/png_stream_interlaced_test.c)
    qw_png_test(quirewise_png_apng_test tests/png_apng_test.c)
    qw_png_test(quirewise_png_apng_encode_test
        tests/png_apng_encode_test.c)
    qw_png_test(quirewise_png_16bit_test tests/png_16bit_test.c)
    qw_png_test(quirewise_png_apng_encode16_test
        tests/png_apng_encode16_test.c)
    qw_png_test(quirewise_png_trns_encode_test tests/png_trns_encode_test.c)
    qw_png_test(quirewise_png_metadata_test tests/png_metadata_test.c)
    qw_png_test(quirewise_png_encode_generic_test
        tests/png_encode_generic_test.c)
    qw_png_test(quirewise_png_apng_stream_test tests/png_apng_stream_test.c)
    qw_png_test(quirewise_png_apng_encode_ex_test
        tests/png_apng_encode_ex_test.c)

    if(TARGET pngcmd)
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if(Python3_Interpreter_FOUND)
            add_test(NAME quirewise_png_tool
                COMMAND "${Python3_EXECUTABLE}"
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/png_tool_test.py"
                        "$<TARGET_FILE:pngcmd>"
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/png")
        else()
            message(STATUS "Python3 not found; quirewise_png_tool is skipped")
        endif()
    endif()
endif()
