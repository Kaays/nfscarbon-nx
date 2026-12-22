# nfscarbon-nx: the deko3d renderer at Direct3D level linked into the NRO (DEKO3D=on; docs/deko3d-port.md). After
# nfsmw-nx's cmake/banjo_renut_gpu.cmake (StevensND, GPL-3.0): the engine of renut_nx_ultimate_base (app/renut) as an
# OBJECT library, with Carbon's layer (src/deko3d) in it. An OBJECT library, not a static one: the layer's hooks replace
# the generated code's weak sub_X definitions, and a static archive's members are only pulled in for undefined
# symbols, so the hooks would silently not be linked.
#
# Included by app/CMakeLists.txt after the nfscarbon target exists, only on the Switch with NFSCARBON_DEKO3D. The
# renderer is chosen at boot (nfscarbon_renderer = "deko3d"); the current renderer stays the default.

set(NFSCARBON_RENUT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/renut")
set(NFSCARBON_DEKO3D_TOOLS "${CMAKE_CURRENT_SOURCE_DIR}/../out/deko3d_tools")

# The engine's Carbon form: its own D3D runs (no native D3D runtime), Carbon's device layout, no Katamari hooks.
set(NFSCARBON_MOTOR_BASE ON)

# The engine's gpu.cmake asks for a folder of dumped shader containers (its PC cache build); this build embeds no game
# shader (they come from the installer's package beside the NRO), so an empty folder in the build tree.
set(RENUT_SHADER_DUMP_DIR "${CMAKE_BINARY_DIR}/renut_shader_dump")
file(MAKE_DIRECTORY "${RENUT_SHADER_DUMP_DIR}")
# The game shader table: tools/deko3d_game_shaders.sh writes it from the game's own shader containers (game data, never
# committed) into out/deko3d_game_shaders/; without it src/deko3d/carbon_d3d_compat.cpp defines an empty one. The
# shaders' GLSL is deko3d_glsl.bin beside the NRO.
set(NFSCARBON_GAME_SHADER_TABLE "${CMAKE_CURRENT_SOURCE_DIR}/../out/deko3d_game_shaders/shader_cache_switch.cpp")
function(banjo_renut_shader_cache_override TARGET)
    if(EXISTS "${NFSCARBON_GAME_SHADER_TABLE}")
        target_sources(${TARGET} PRIVATE "${NFSCARBON_GAME_SHADER_TABLE}")
        target_compile_definitions(${TARGET} PRIVATE NFSCARBON_GAME_SHADER_TABLE=1)
        message(STATUS "nfscarbon: game shader table ${NFSCARBON_GAME_SHADER_TABLE} built in")
    else()
        message(STATUS "nfscarbon: no game shader table (tools/deko3d_game_shaders.sh): every game shader is missing")
    endif()
endfunction()

# The host shaders' deko3d blobs (gpu.cmake renut_host_shader: DXC, SPIRV-Cross, uam), with the PC tools
# tools/deko3d_tools.sh builds.
set(BANJO_DEKO3D_HOST_SHADERS ON)
set(BANJO_DEKO3D_SPIRV_CROSS "${NFSCARBON_DEKO3D_TOOLS}/spirv-cross-build/spirv-cross")
set(BANJO_DEKO3D_UAM "${NFSCARBON_DEKO3D_TOOLS}/uam-build/uam")
set(NFSCARBON_DXC_DIR "${NFSCARBON_DEKO3D_TOOLS}/dxc-bin")
foreach(_tool "${BANJO_DEKO3D_SPIRV_CROSS}" "${BANJO_DEKO3D_UAM}" "${NFSCARBON_DXC_DIR}/bin/x64/dxc-linux")
    if(NOT EXISTS "${_tool}")
        message(FATAL_ERROR "No ${_tool}: run tools/deko3d_tools.sh first")
    endif()
endforeach()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(PYTHON_EXECUTABLE "${Python3_EXECUTABLE}")

# The engine's SDK names o1heap rex::o1heap.
if(TARGET o1heap AND NOT TARGET rex::o1heap)
    add_library(rex::o1heap ALIAS o1heap)
endif()

include("${NFSCARBON_RENUT_DIR}/renut_engine/gpu/gpu.cmake")
# gpu.cmake looks for DXC next to XenosRecomp; this tree keeps it with the other PC tools.
set(RENUT_DXC env "LD_LIBRARY_PATH=${NFSCARBON_DXC_DIR}/lib/x64" "${NFSCARBON_DXC_DIR}/bin/x64/dxc-linux")

add_library(nfscarbon_deko3d OBJECT
    "${NFSCARBON_RENUT_DIR}/renut_engine/gpu/banjo_renut_select.cpp"
    "${NFSCARBON_RENUT_DIR}/renut_engine/gpu/banjo_renut_tuning.cpp"
    "${NFSCARBON_RENUT_DIR}/renut_engine/gpu/ultimate.cpp"
    "${NFSCARBON_RENUT_DIR}/renut_engine/gpu/sasrt_gpu_round.cpp"
    "${NFSCARBON_RENUT_DIR}/renut_engine/gpu/ssasr_host50.cpp"
    "${NFSCARBON_RENUT_DIR}/renut_engine/gpu/banjo_renut_checks.cpp"
    "${NFSCARBON_RENUT_DIR}/renut_engine/gpu/banjo_renut_record.cpp"
    "${NFSCARBON_RENUT_DIR}/renut_engine/gpu/banjo_renut_deko3d.cpp"
    "${NFSCARBON_RENUT_DIR}/renut_engine/display_sync.cpp"
    "${NFSCARBON_RENUT_DIR}/renut_engine/perf/frame_stats.cpp"
    # Carbon's side: what the engine expects of the app, and its start and stop.
    "${CMAKE_CURRENT_SOURCE_DIR}/src/deko3d/carbon_d3d_compat.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/deko3d/carbon_d3d_app.cpp")
# Carbon's layer, the hooks at the game's D3D: as they are for the USA edition, translated for another
# (tools/region_sources.py writes them into src_<region>/ with the other hooks; app/CMakeLists.txt leaves them out
# of the game's own list).
if(NFSCARBON_REGION STREQUAL "usa")
    target_sources(nfscarbon_deko3d PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/deko3d/carbon_d3d_ring.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/deko3d/carbon_d3d_draw.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/deko3d/carbon_d3d_resources.cpp")
else()
    file(GLOB _layer CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src_${NFSCARBON_REGION}/carbon_d3d_*.cpp")
    if(NOT _layer)
        message(FATAL_ERROR "No src_${NFSCARBON_REGION}/carbon_d3d_*.cpp: run REGION=${NFSCARBON_REGION} tools/codegen.sh "
                            "(or an address of the layer was not found in this edition: see its output)")
    endif()
    target_sources(nfscarbon_deko3d PRIVATE ${_layer})
endif()
target_include_directories(nfscarbon_deko3d PRIVATE
    "${NFSCARBON_RENUT_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/deko3d"
    # The Switch thread helpers (threading_switch.h, through renut/me/me_platform_compat.h).
    "${REXSDK_DIR}/src/core")
target_link_libraries(nfscarbon_deko3d PRIVATE rex::runtime)
# Dear ImGui's headers from the SDK's copy (sdk/thirdparty/imgui), whose objects the runtime already links: its
# include folder only, not the OBJECT library (a second copy of every symbol). The engine's gpu.cmake names
# app/thirdparty/imgui, which this tree does not carry.
target_include_directories(nfscarbon_deko3d PRIVATE $<TARGET_PROPERTY:imgui,INTERFACE_INCLUDE_DIRECTORIES>)
target_compile_definitions(nfscarbon_deko3d PRIVATE
    NFSCARBON_MOTOR RENUT_GAME_D3D KATAMARI_RENUT_HOOKS=0 BANJO_DEKO3D=1
    # deko3d only: the engine does not try a Vulkan device of its own (the native renderer's NVK stays its own).
    BANJO_SWITCH_NO_VULKAN=1
    # The engine's diagnostic censuses compiled out, as nfsmw-nx's renderer (BANJO_SWITCH_DIAG_CENSUS off): checks on
    # every draw for logs nobody reads here.
    RENUT_DIAG_CENSUS_OFF)
# The compiler settings nfsmw-nx builds the same engine and plume with: atomics written inline (the default calls a
# helper that looks for LSE atomics, which the Cortex-A57 does not have, on every one), and without GCC's early register
# allocation, which it found to drop NEON table lookups. -fno-strict-aliasing: the SDK's own setting, which reaches only
# its folder.
include(CheckCXXCompilerFlag)
check_cxx_compiler_flag(-mno-outline-atomics NFSCARBON_HAS_NO_OUTLINE_ATOMICS)
check_cxx_compiler_flag(-mearly-ra=none NFSCARBON_HAS_EARLY_RA)
foreach(_target nfscarbon_deko3d plume)
    target_compile_options(${_target} PRIVATE -fno-strict-aliasing)
    if(NFSCARBON_HAS_NO_OUTLINE_ATOMICS)
        target_compile_options(${_target} PRIVATE -mno-outline-atomics)
    endif()
    if(NFSCARBON_HAS_EARLY_RA)
        target_compile_options(${_target} PRIVATE -mearly-ra=none)
    endif()
endforeach()
if(COMMAND rexglue_apply_target_settings)
    rexglue_apply_target_settings(nfscarbon_deko3d)
endif()
renut_gpu_setup(nfscarbon_deko3d)

target_link_libraries(nfscarbon PRIVATE nfscarbon_deko3d)
# The app's side (src/nfscarbon_app.h, src/nfscarbon_switch.cpp, src/ring_wait_hook.cpp) with the renderer.
target_compile_definitions(nfscarbon PRIVATE NFSCARBON_DEKO3D_LAYER=1)
message(STATUS "nfscarbon: deko3d renderer at Direct3D level linked in (nfscarbon_renderer = \"deko3d\" to use it)")
