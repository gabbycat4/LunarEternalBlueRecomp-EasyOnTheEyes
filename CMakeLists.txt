cmake_minimum_required(VERSION 3.21)
project(LunarRecomp VERSION 0.2.1 LANGUAGES C CXX)

# Shared Sega CD engine: git submodule external/segacdrecomp (mstan/segacdrecomp,
# pinned; tools/lunar_engine_setup.sh). patches/segacdrecomp-probe.patch is applied in
# its working tree for capture runs only; the game itself does not need it.
set(SEGACD_ENGINE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/external/segacdrecomp"
    CACHE PATH "Shared Sega CD engine source root")
if(NOT EXISTS "${SEGACD_ENGINE_ROOT}/runner/cd/machine.h")
    message(FATAL_ERROR "Sega CD engine not found at ${SEGACD_ENGINE_ROOT}")
endif()
file(STRINGS "${SEGACD_ENGINE_ROOT}/runner/cd/audio_native.h" _lunar_savestate_patch
     REGEX "segacd_native_audio_save")
if(NOT _lunar_savestate_patch)
    message(FATAL_ERROR "Engine patch missing: run tools/lunar_engine_patches.sh (save states need it)")
endif()
if(SEGACD_BUILD_NATIVE_RUNNER AND NOT SEGACD_BIOS_PROBE_MODULE_DIR)
    message(FATAL_ERROR "Generate the owned-input catalogs with tools/lunar_generate.py first.")
endif()

set(SEGACD_GAME_TARGET LunarRecomp)
set(SEGACD_GAME_SOURCES
    game/standalone.c game/standalone_program.c game/lunar_services.c
    game/presentation.c game/presentation_ui.c game/lunar_motion.c game/lunar_video.c game/lunar_wide.c game/lunar_mods.c game/lunar_ff.c game/lunar_state.c game/lunar_slots.c game/lunar_pad.c)
list(TRANSFORM SEGACD_GAME_SOURCES PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
# The engine would use the system's OpenSSL just to check the disc image. The AppImage then starts only where the
# same OpenSSL version is installed (v0.1.0 needed libcrypto.so.4). Its own SHA-256 does the same job.
set(CMAKE_DISABLE_FIND_PACKAGE_OpenSSL TRUE)
# Menu library with our own small patch (green / yellow values, the note over the picture). The first
# declaration wins, so this one is used instead of the engine's (runner/cd/recomp_ui.cmake): keep the
# same repository and commit as there. An own copy (-DSEGACD_RECOMP_UI_ROOT=...) must have the patch.
include(FetchContent)
FetchContent_Declare(segacd_recomp_ui_source
    GIT_REPOSITORY https://github.com/mstan/recomp-ui.git
    GIT_TAG b9ef2f539be3622eeb0e7d4a2ff33c8edf129667
    GIT_SHALLOW FALSE
    PATCH_COMMAND "${CMAKE_COMMAND}" "-DPATCH_FILE=${CMAKE_CURRENT_SOURCE_DIR}/patches/recomp-ui-value-look.patch"
                  -P "${CMAKE_CURRENT_SOURCE_DIR}/patches/apply_recomp_ui.cmake")
add_subdirectory("${SEGACD_ENGINE_ROOT}" runtime)
# Battle fast-forward: sped-up sound collects the finished frames pushed to the DRC bridge (game/lunar_ff.c).
if(MSVC)
    message(WARNING "MSVC has no --wrap: battle fast-forward sound (game/lunar_ff.c) needs GCC/Clang (MSYS2 UCRT64 on Windows)")
else()
    target_link_options(LunarRecomp PRIVATE "-Wl,--wrap=rab_push,--wrap=rab_try_push_prepared")
endif()
