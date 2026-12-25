# nfscarbon-nx - Need for Speed: Carbon (Xbox 360) on the Nintendo Switch
#
# The game is nfs-carbon-recomp (Sampreeth004): its manifest and its hooks. The
# Switch side is nfsmw-nx (StevensND): the ReXGlue SDK with the Horizon layer
# (../sdk), the devkitA64 toolchain (../tools/switch) and the deko3d renderer
# at Direct3D level (renut/, from renut_nx_ultimate_base by ChanseyIsTheBest),
# with Carbon's own layer on top (src/deko3d).
#
# SDK boilerplate lives in generated/rexglue.cmake (written by the code
# generator, see ../tools/codegen.sh).

cmake_minimum_required(VERSION 3.25)
project(nfscarbon LANGUAGES CXX)
# This port's version: the NRO's, and the one the updater compares with GitHub's latest release.
set(NFSCARBON_VERSION "2.0.0")

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/generated/rexglue.cmake")
    message(FATAL_ERROR
        "app/generated/rexglue.cmake is missing: run the code generator first "
        "(tools/codegen.sh, see README.md).")
endif()
if(NOT REXGLUE_PLATFORM_SWITCH)
    message(FATAL_ERROR "nfscarbon-nx builds for the Nintendo Switch only (tools/build.sh): its renderer draws with deko3d.")
endif()
include(generated/rexglue.cmake)

set(NFSCARBON_SOURCES
    src/main.cpp
    # Unregistered indirect calls are logged and skipped instead of fatal.
    src/dispatch_tolerance.cpp
    # nvdrv memory, GPU clock and overlays.
    src/nfscarbon_switch.cpp
    # The Xbox 360 GPU's registers and vblank interrupt, which the game's D3D needs besides drawing.
    src/guest_gpu.cpp
    # The game's two render threads sleep until the frame flag changes (no Sleep(0) loops).
    src/frame_handoff_hook.cpp
    # The frame executor off the audio mixer's core while the mixer works.
    src/executor_place.cpp
    # The game's audio mixer thread above the other game threads.
    src/audio_thread_hook.cpp
    # The game's audio server: wait for its packet before each audio frame, rescue it if it stalls.
    src/audio_server_hook.cpp
    # Native versions of the audio server's hottest loops (gain sum, filter, resampler).
    src/audio_native.cpp
    # Native point transform and 4x4 matrix product (the game's vector math, same results).
    src/math_native.cpp
    # The parameters of the game's effects taken to the device natively (same results).
    src/effect_native.cpp
    # The game's visibility test of a box, native (called by the recompiled one: tools/prefetch_hints.py).
    src/frustum_native.cpp
    # The world's second headlight stays with its car (the race flash; called by the recompiled code, as above).
    src/headlight_hold.cpp
    # Small C++ allocations from free lists of each thread instead of malloc's one lock (Switch).
    src/small_alloc.cpp
    # Optional scene detail trim: scales the projected object size the game's LOD test sees.
    src/lod_bias_hook.cpp
    # Videos (cutscenes and the in-race picture-in-picture faces) through FFmpeg's WMV3 decoder.
    src/video_hook.cpp
    src/video_wmv3.cpp
    # The game menu (L + R + D-pad right) with Carbon's settings, and the update from the console (L + R + D-pad down).
    src/menu/game_menu.cpp
    src/menu/carbon_menu.cpp
    src/menu/carbon_update.cpp
    src/menu/carbon_update_toml.cpp
    src/menu/menu_platform.cpp
    src/menu/prepare_window.cpp
    # achievements/names.toml (names, texts, gamerscore from the XDBF) for store apps such as PortZone.
    src/achievement_names.cpp
    # PGO: profile dump of the instrumented build (empty unless NFSCARBON_PGO=generate).
    src/nfscarbon_pgo.cpp
)

# The deko3d renderer (docs/deko3d-port.md): plume's deko3d back end and uam (thirdparty/, as nfsmw-nx vendors them), the
# engine (renut/) and Carbon's layer (src/deko3d/), linked in by cmake/deko3d_engine.cmake below.
set(PLUME_PLATFORM_SWITCH ON CACHE BOOL "" FORCE)
set(PLUME_SWITCH_DEVKITPRO "${DEVKITPRO}" CACHE PATH "" FORCE)
set(PLUME_SWITCH_UAM_DIR "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/uam" CACHE PATH "" FORCE)
set(PLUME_DEKO3D ON CACHE BOOL "" FORCE)
add_subdirectory(thirdparty/plume "${CMAKE_BINARY_DIR}/plume")

# Edition (tools/build.sh REGION=...). The hooks listed in hooks_usa.txt name addresses of the USA
# default.xex, so another edition builds without them until its own addresses are found.
set(NFSCARBON_REGION "usa" CACHE STRING "Game edition this build is for (usa, pal, ...)")
if(NOT NFSCARBON_REGION STREQUAL "usa")
    file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/hooks_usa.txt" NFSCARBON_USA_HOOKS REGEX "^src/")
    list(REMOVE_ITEM NFSCARBON_SOURCES ${NFSCARBON_USA_HOOKS})
    # The same hooks translated to this edition's addresses (tools/region_sources.py, run by codegen.sh).
    file(GLOB NFSCARBON_REGION_HOOKS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src_${NFSCARBON_REGION}/*.cpp")
    # The deko3d layer's hooks (src/deko3d/carbon_d3d_*.cpp) go into the renderer's own target
    # (cmake/deko3d_engine.cmake).
    list(FILTER NFSCARBON_REGION_HOOKS EXCLUDE REGEX "/carbon_d3d_[^/]*\\.cpp$")
    list(APPEND NFSCARBON_SOURCES ${NFSCARBON_REGION_HOOKS})
    message(STATUS "Edition ${NFSCARBON_REGION}: hooks from src_${NFSCARBON_REGION}/ (${NFSCARBON_REGION_HOOKS})")
endif()

add_executable(nfscarbon ${NFSCARBON_SOURCES})
# FFmpeg (built by the SDK) for the WMV3 video decoder.
target_link_libraries(nfscarbon PRIVATE libavcodec libavutil)

rexglue_setup_target(nfscarbon)

# The game menu's fonts (Dear ImGui's misc/fonts; licences in THIRD_PARTY_NOTICES.md) and the nfscarbon.toml this version
# ships with (what the player changed is told from it when an update brings a new one), as headers.
set(_menu_dir "${CMAKE_BINARY_DIR}/menu")
set(_menu_fonts_dir "${REXSDK_DIR}/thirdparty/imgui/misc/fonts")
set(_menu_fonts "// Made by app/CMakeLists.txt from sdk/thirdparty/imgui/misc/fonts (do not edit).\n#pragma once\n")
foreach(_pair "kMenuFontProggyTiny:ProggyTiny.ttf" "kMenuFontRoboto:Roboto-Medium.ttf" "kMenuFontKarla:Karla-Regular.ttf"
              "kMenuFontCousine:Cousine-Regular.ttf")
    string(REPLACE ":" ";" _parts "${_pair}")
    list(GET _parts 0 _var)
    list(GET _parts 1 _file)
    file(READ "${_menu_fonts_dir}/${_file}" _hex HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _hex "${_hex}")
    string(APPEND _menu_fonts "alignas(4) static const unsigned char ${_var}[] = {${_hex}};\n")
endforeach()
file(CONFIGURE OUTPUT "${_menu_dir}/game_menu_fonts.h" CONTENT "${_menu_fonts}" @ONLY)
set(_shipped_toml "${CMAKE_CURRENT_SOURCE_DIR}/nfscarbon.toml")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_shipped_toml}")
file(READ "${_shipped_toml}" _shipped_toml_text)
file(CONFIGURE OUTPUT "${_menu_dir}/shipped_toml.h" CONTENT
"// Made by app/CMakeLists.txt from app/nfscarbon.toml (do not edit).
#pragma once
inline constexpr const char* kShippedToml = R\"CARBONTOML(@_shipped_toml_text@)CARBONTOML\";
" @ONLY)
target_include_directories(nfscarbon PRIVATE "${_menu_dir}")
target_compile_definitions(nfscarbon PRIVATE "NFSCARBON_VERSION=\"${NFSCARBON_VERSION}\""
                           "NFSCARBON_REGION_NAME=\"${NFSCARBON_REGION}\"")
# The updater needs devkitPro's curl (sudo dkp-pacman -S switch-curl, which brings zlib). Without it the game builds all
# the same and does not look for new versions.
set(_curl "${DEVKITPRO}/portlibs/switch/lib/libcurl.a")
set(_zlib "${DEVKITPRO}/portlibs/switch/lib/libz.a")
if(EXISTS "${_curl}" AND EXISTS "${_zlib}")
    target_compile_definitions(nfscarbon PRIVATE NFSCARBON_UPDATER=1)
    set_property(SOURCE src/menu/carbon_update.cpp APPEND PROPERTY INCLUDE_DIRECTORIES
                 "${DEVKITPRO}/portlibs/switch/include" "${REXSDK_DIR}/thirdparty/inja/third_party/include")
    target_link_libraries(nfscarbon PRIVATE "${_curl}" "${_zlib}")
    message(STATUS "Updater: on (version ${NFSCARBON_VERSION}, edition ${NFSCARBON_REGION})")
else()
    message(STATUS "Updater: OFF, no libcurl in ${DEVKITPRO}/portlibs/switch (sudo dkp-pacman -S switch-curl)")
endif()

# The deko3d renderer and Carbon's layer.
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/deko3d_engine.cmake")

# LTO over the game code and the app, as nfsmw-nx does (MW: 144 MB of
# generated C++ needs -flto=2 to fit in 16 GB of RAM). Run
# tools/direct_calls.py after codegen so calls between unhooked game
# functions can be inlined across files.
option(NFSCARBON_LTO "LTO over the game code and the app (Switch)" ON)
# Profile-guided optimization in two builds from the same build folder (nfsmw-nx docs/toolchain.md):
#   generate: instrumented, no LTO; the game writes the profile to sdmc:/switch/nfscarbon-nx/pgo every
#             3 minutes (src/nfscarbon_pgo.cpp).
#   use:      the .gcda files copied to pgo_<region>/ at the root of the repository; LTO on.
# The generated code and the sources must not change between the two.
set(NFSCARBON_PGO "" CACHE STRING "Profile-guided optimization: empty, generate or use")
# One profile per edition (their code differs): pgo_usa/, pgo_pal/, ... at the root of the repository.
get_filename_component(NFSCARBON_PGO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../pgo_${NFSCARBON_REGION}" ABSOLUTE)
if(NFSCARBON_PGO STREQUAL "generate")
    # -fno-profile-values: libgcov's indirect-call profiler reads TLS with mrs tpidr_el0, which is 0
    # on Horizon (libnx uses -mtp=soft): the instrumented build crashed before main in nfsmw-nx.
    set(NFSCARBON_PGO_OPTIONS -fprofile-generate=${NFSCARBON_PGO_DIR}
                              "-fprofile-prefix-path=${CMAKE_BINARY_DIR}"
                              -fprofile-update=single -fno-profile-values)
    target_link_options(nfscarbon PRIVATE -fprofile-generate -Wl,--wrap=fopen)
    target_compile_definitions(nfscarbon PRIVATE NFSCARBON_PGO_GENERATE=1
                               "NFSCARBON_PGO_DIR=\"${NFSCARBON_PGO_DIR}\"")
    if(NOT NFSCARBON_REGION STREQUAL "usa")
        target_compile_definitions(nfscarbon PRIVATE
            "NFSCARBON_PGO_SD_DIR=\"sdmc:/switch/nfscarbon-nx/pgo_${NFSCARBON_REGION}\"")
    endif()
    set(NFSCARBON_LTO OFF)
elseif(NFSCARBON_PGO STREQUAL "use")
    # -fprofile-correction: counters updated by several threads without synchronization come out
    # negative, and GCC rejects them as a corrupt profile without it.
    set(NFSCARBON_PGO_OPTIONS -fprofile-use=${NFSCARBON_PGO_DIR}
                              "-fprofile-prefix-path=${CMAKE_BINARY_DIR}"
                              -fprofile-partial-training -fno-profile-values -fprofile-correction
                              -Wno-missing-profile -Wno-error=coverage-mismatch)
    # A profile made from another edition's (tools/carry_profile.py): the lines differ in every function, and GCC says so
    # for each of them. The flow is compared all the same.
    if(EXISTS "${NFSCARBON_PGO_DIR}/CARRIED")
        list(APPEND NFSCARBON_PGO_OPTIONS -Wno-coverage-mismatch)
    endif()
    target_link_options(nfscarbon PRIVATE -fprofile-use -fprofile-partial-training -fprofile-correction)
elseif(NOT NFSCARBON_PGO STREQUAL "")
    message(FATAL_ERROR "NFSCARBON_PGO must be empty, generate or use (it is '${NFSCARBON_PGO}')")
endif()
# nfscarbon_register.cpp is one function of ~72,800 SetFunction calls that runs once at startup.
# At -O3 it took GCC over 80 minutes in an instrumented (PGO=generate) build; -O1 and no arc
# counters make it a matter of seconds, and nothing at run time depends on how fast it is.
set(NFSCARBON_REGISTER_SRC "${CMAKE_CURRENT_SOURCE_DIR}/generated/default/nfscarbon_register.cpp")
if(EXISTS "${NFSCARBON_REGISTER_SRC}")
    set_property(SOURCE "${NFSCARBON_REGISTER_SRC}" APPEND PROPERTY COMPILE_OPTIONS -O1)
    if(NFSCARBON_PGO STREQUAL "generate")
        set_property(SOURCE "${NFSCARBON_REGISTER_SRC}" APPEND PROPERTY COMPILE_OPTIONS -fno-profile-arcs)
    endif()
endif()
if(NFSCARBON_PGO_OPTIONS)
    foreach(target nfscarbon_recomp nfscarbon)
        if(TARGET ${target})
            target_compile_options(${target} PRIVATE ${NFSCARBON_PGO_OPTIONS})
        endif()
    endforeach()
    # The deko3d renderer and plume too: the render thread is the frame's limit from 2,000 to 3,400 draws (2026-12-22).
    foreach(target nfscarbon_deko3d plume)
        target_compile_options(${target} PRIVATE "$<$<COMPILE_LANGUAGE:C,CXX>:${NFSCARBON_PGO_OPTIONS}>")
    endforeach()
    message(STATUS "PGO: ${NFSCARBON_PGO} (profile folder ${NFSCARBON_PGO_DIR})")
endif()
if(NFSCARBON_LTO)
    foreach(target nfscarbon_recomp nfscarbon)
        if(TARGET ${target})
            target_compile_options(${target} PRIVATE -flto -fno-fat-lto-objects)
        endif()
    endforeach()
    # The deko3d renderer and plume with it, as nfsmw-nx (2026-12-22). Out of it: the file that defines a --wrap
    # function (the link has to see an ordinary definition).
    option(NFSCARBON_DEKO3D_LTO "The deko3d renderer in the LTO too" ON)
    if(NFSCARBON_DEKO3D_LTO)
        foreach(target nfscarbon_deko3d plume)
            target_compile_options(${target} PRIVATE "$<$<COMPILE_LANGUAGE:C,CXX>:-flto;-fno-fat-lto-objects>")
        endforeach()
        set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/plume/plume_deko3d.cpp"
                     TARGET_DIRECTORY plume APPEND PROPERTY COMPILE_OPTIONS -fno-lto)
    endif()
    target_link_options(nfscarbon PRIVATE -flto=2 -flto-partition=balanced)
endif()

# sqrt as one instruction: without this GCC adds a call into the C library for errno, which the game's code never
# reads. The results are the same. On both targets, or GCC does not inline between them. From nfsmw-nx.
foreach(target nfscarbon_recomp nfscarbon)
    if(TARGET ${target})
        target_compile_options(${target} PRIVATE -fno-math-errno)
    endif()
endforeach()

# A/B: -O2 gives smaller code than the default -O3 (the A57 has a 48 KB
# instruction cache). Off by default, as in nfsmw-nx.
option(NFSCARBON_RECOMP_O2 "Compile the translated code with -O2 instead of -O3" OFF)
if(NFSCARBON_RECOMP_O2 AND TARGET nfscarbon_recomp)
    target_compile_options(nfscarbon_recomp PRIVATE -O2)
endif()

# Hot functions grouped at the start of .text (function_order.ld, from console stack sampling in
# Race Wars, Canyon and the menus; tools/hot_functions.py). Tens of MB of code against the A57's
# 48 KB instruction cache and small TLB: scattered hot code walks the page tables on far jumps.
# It only moves functions. Needs binutils 2.43+ (--section-ordering-file).
# Each edition has its own function names, so its own file: function_order_<region>.ld
# (tools/stack_profile.py --order-out); function_order.ld (USA) otherwise.
option(NFSCARBON_FUNCTION_ORDER "Group the hot functions at the start of .text" ON)
set(NFSCARBON_ORDER_FILE "${CMAKE_CURRENT_SOURCE_DIR}/function_order_${NFSCARBON_REGION}.ld")
if(NOT EXISTS "${NFSCARBON_ORDER_FILE}")
    set(NFSCARBON_ORDER_FILE "${CMAKE_CURRENT_SOURCE_DIR}/function_order.ld")
endif()
if(NFSCARBON_FUNCTION_ORDER AND EXISTS "${NFSCARBON_ORDER_FILE}")
    message(STATUS "Function order: ${NFSCARBON_ORDER_FILE}")
    target_link_options(nfscarbon PRIVATE "-Wl,--section-ordering-file,${NFSCARBON_ORDER_FILE}")
    set_property(TARGET nfscarbon APPEND PROPERTY LINK_DEPENDS "${NFSCARBON_ORDER_FILE}")
    # libnx's start-up code must stay at address 0 or the NRO does not boot (nfsmw-nx lost four
    # builds to this). Stop the build if the ordering moved it.
    add_custom_command(TARGET nfscarbon POST_BUILD
        COMMAND ${CMAKE_COMMAND} -DNM=${CMAKE_NM} -DELF=$<TARGET_FILE:nfscarbon>
                -P ${CMAKE_CURRENT_SOURCE_DIR}/../tools/switch/cmake/check_start.cmake
        VERBATIM)
endif()

# Homebrew Menu icon: a 256x256 JPEG (the game's artwork, (c) Electronic Arts).
# Without it the NRO gets libnx's default icon.
# A personal icon in nfscarbon_icon_local.jpg (ignored by git, tools/make_icon.py) takes precedence.
set(NFSCARBON_ICON "${CMAKE_CURRENT_SOURCE_DIR}/../tools/switch/icon/nfscarbon_icon_local.jpg")
if(NOT EXISTS "${NFSCARBON_ICON}")
    set(NFSCARBON_ICON "${CMAKE_CURRENT_SOURCE_DIR}/../tools/switch/icon/nfscarbon_icon.jpg")
endif()
set(NFSCARBON_ICON_ARG)
if(EXISTS "${NFSCARBON_ICON}")
    set(NFSCARBON_ICON_ARG ICON "${NFSCARBON_ICON}")
endif()
rexglue_switch_add_nro(nfscarbon
    NAME "Need for Speed Carbon"
    AUTHOR "Kaays"
    VERSION "${NFSCARBON_VERSION}"
    ${NFSCARBON_ICON_ARG})
