cmake_minimum_required(VERSION 3.21)
project(glimmerdeep_wii VERSION 1.10.0 LANGUAGES C CXX)

if(NOT WII)
    message(FATAL_ERROR "Configure with the Wii toolchain file: -DCMAKE_TOOLCHAIN_FILE=cmake/WiiToolchain.cmake")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Wiistero: the pre-built wii-ppc pack from the faqro/wiistero-homebrew release (downloaded and checked against the SHA-256
# below; nothing is compiled). To change version: set the tag and the `archive.sha256` of the release's wiistero-<version>-wii-ppc.pack.json.
set(WIISTERO_TAG    "v0.27.0a5"  CACHE STRING "Release tag of faqro/wiistero-homebrew to use")
set(WIISTERO_SHA256 "6b12e72690cc0ef57804bde4433acdc4851ba8b4d0bdc36118e85010c457e289" CACHE STRING "SHA-256 of that release's wii-ppc archive")
set(WIISTERO_PACK_DIR "" CACHE PATH "An already unpacked wii-ppc pack to use instead of downloading one (for example a local build)")
if(WIISTERO_PACK_DIR)
    find_package(wiistero CONFIG REQUIRED PATHS "${WIISTERO_PACK_DIR}/cmake" NO_DEFAULT_PATH)
else()
    include(cmake/WiisteroFetch.cmake)
    wiistero_use_prebuilt(TARGET wii-ppc GIT https://github.com/faqro/wiistero-homebrew
                          TAG ${WIISTERO_TAG} SHA256 ${WIISTERO_SHA256})
endif()

file(GLOB_RECURSE GAME_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/assets_gen/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/assets_gen/*.c")

add_executable(glimmerdeep ${GAME_SOURCES})
target_include_directories(glimmerdeep PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/assets_gen")
target_compile_options(glimmerdeep PRIVATE
    -O2 -Wall -Wextra -Wno-unused-parameter -fno-rtti)
target_link_libraries(glimmerdeep PRIVATE wiistero::wiistero fat wiiuse bte aesnd ogc m)

find_program(WII_ELF2DOL elf2dol HINTS "$ENV{DEVKITPRO}/tools/bin")
if(WII_ELF2DOL)
    add_custom_command(TARGET glimmerdeep POST_BUILD
        COMMAND ${WII_ELF2DOL} $<TARGET_FILE:glimmerdeep> "${CMAKE_CURRENT_BINARY_DIR}/boot.dol"
        COMMENT "Creating boot.dol")
endif()
