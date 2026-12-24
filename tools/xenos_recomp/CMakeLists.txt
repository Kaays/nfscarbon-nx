# nfscarbon-nx: XenosRecomp (app/thirdparty/reblue-XenosRecomp, MIT) built as a PC tool for the deko3d renderer's game
# shaders (tools/deko3d_game_shaders.sh). The vendored copy carries no fmt and no dxc-bin, and zstd and xxHash without
# their CMake files, so this project defines the targets its CMakeLists.txt links against and builds it from there:
#   fmt::fmt                         the SDK's fmt (sdk/thirdparty/fmt, tools/fetch_thirdparty.py)
#   Microsoft::DirectXShaderCompiler out/deko3d_tools/dxc-bin (tools/deko3d_tools.sh)
#   xxHash::xxhash, libzstd_static   the copies vendored with XenosRecomp
# Renut's form (RENUT_RECOMP), with the options nfsmw-nx's build gives it (cmake/banjo_renut_gpu.cmake).
cmake_minimum_required(VERSION 3.20)
project(nfscarbon_xenos_recomp C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

get_filename_component(ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(XR "${ROOT}/app/thirdparty/reblue-XenosRecomp")
set(NFSCARBON_FMT_DIR "${ROOT}/sdk/thirdparty/fmt" CACHE PATH "fmt sources")
set(NFSCARBON_DXC_BIN "${ROOT}/out/deko3d_tools/dxc-bin" CACHE PATH "renderbag/dxc-bin checkout")

add_subdirectory("${NFSCARBON_FMT_DIR}" fmt EXCLUDE_FROM_ALL)
add_subdirectory("${NFSCARBON_DXC_BIN}" dxc-bin)

add_library(nfscarbon_xxhash STATIC "${XR}/thirdparty/xxHash/xxhash.c")
target_include_directories(nfscarbon_xxhash PUBLIC "${XR}/thirdparty/xxHash")
add_library(xxHash::xxhash ALIAS nfscarbon_xxhash)

file(GLOB _zstd_sources "${XR}/thirdparty/zstd/lib/common/*.c" "${XR}/thirdparty/zstd/lib/compress/*.c"
                        "${XR}/thirdparty/zstd/lib/decompress/*.c")
add_library(libzstd_static STATIC ${_zstd_sources})
target_include_directories(libzstd_static PUBLIC "${XR}/thirdparty/zstd/lib")
target_compile_definitions(libzstd_static PRIVATE ZSTD_DISABLE_ASM)

set(XENOS_RECOMP_RENUT ON CACHE BOOL "" FORCE)
set(XENOS_RECOMP_DXIL OFF CACHE BOOL "" FORCE)
add_subdirectory("${XR}/XenosRecomp" XenosRecomp)
# POSITION5-9 in the places of BLENDWEIGHT1-3, COLOR2 and NORMAL1 (shader_common.h): vertex shader B620001712A55EB1 reads the
# first two, and none of Carbon's reads the ones that go. The engine must have the same (app/cmake/deko3d_engine.cmake).
target_compile_definitions(XenosRecomp PRIVATE RENUT_VERTEX_INPUTS_MORPH)
# fmt 11 and later: fmt/core.h (which pch.h includes) no longer brings fmt::format; fmt/format.h does.
target_compile_options(XenosRecomp PRIVATE -include fmt/format.h)
# Its unions hold anonymous structs inside functions, which Clang takes with -fms-extensions (XenosRecomp's own
# CMakeLists.txt sets it) and GCC does not: build with Clang (tools/deko3d_game_shaders.sh does).
if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "XenosRecomp needs Clang (CC=clang CXX=clang++): GCC refuses its anonymous structs")
endif()
