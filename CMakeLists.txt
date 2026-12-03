cmake_minimum_required(VERSION 3.21)
project(glimmerdeep_wii VERSION 1.8.7 LANGUAGES C CXX)

if(NOT WII)
    message(FATAL_ERROR "Configure with Wiistero's WiiToolchain.cmake: -DCMAKE_TOOLCHAIN_FILE=<wiistero>/cmake/WiiToolchain.cmake")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Use sibling wiistero checkout if present (and its cached deps) unless overridden
if(NOT DEFINED FETCHCONTENT_SOURCE_DIR_WIISTERO AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../wiistero/CMakeLists.txt")
    set(FETCHCONTENT_SOURCE_DIR_WIISTERO "${CMAKE_CURRENT_SOURCE_DIR}/../wiistero" CACHE PATH "" FORCE)
endif()
if(NOT DEFINED FETCHCONTENT_SOURCE_DIR_MBEDTLS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../wiistero/build/_deps/mbedtls-src/CMakeLists.txt")
    set(FETCHCONTENT_SOURCE_DIR_MBEDTLS "${CMAKE_CURRENT_SOURCE_DIR}/../wiistero/build/_deps/mbedtls-src" CACHE PATH "" FORCE)
endif()
if(NOT DEFINED FETCHCONTENT_SOURCE_DIR_LIBDATACHANNEL AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../wiistero/build/_deps/libdatachannel-src/CMakeLists.txt")
    set(FETCHCONTENT_SOURCE_DIR_LIBDATACHANNEL "${CMAKE_CURRENT_SOURCE_DIR}/../wiistero/build/_deps/libdatachannel-src" CACHE PATH "" FORCE)
endif()

set(WIISTERO_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(WIISTERO_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(WIISTERO_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(WIISTERO_BUILD_HARDWARE_TEST OFF CACHE BOOL "" FORCE)

include(FetchContent)
FetchContent_Declare(wiistero
    GIT_REPOSITORY https://github.com/faqro/wiistero.git
    GIT_TAG        main)
FetchContent_MakeAvailable(wiistero)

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
