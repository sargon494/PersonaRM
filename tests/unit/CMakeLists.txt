# ───────────────────────────────────────────────────────────────────────
# tests/unit/ CMakeLists.txt
# ───────────────────────────────────────────────────────────────────────

add_executable(unit_test_core
    test_core.cpp
)

target_link_libraries(unit_test_core PRIVATE
    personarm_core
)

target_compile_features(unit_test_core PRIVATE cxx_std_17)

if(MSVC)
    target_compile_definitions(unit_test_core PRIVATE _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_WARNINGS NOMINMAX)
endif()

add_test(NAME unit_test_core COMMAND unit_test_core)
set_tests_properties(unit_test_core PROPERTIES
    LABELS "unit"
    TIMEOUT 120
)


add_executable(unit_test_phase7 test_phase7.cpp)
target_link_libraries(unit_test_phase7 PRIVATE personarm_core)
target_include_directories(unit_test_phase7 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(unit_test_phase7 PRIVATE cxx_std_17)
add_test(NAME unit_test_phase7 COMMAND unit_test_phase7)
set_tests_properties(unit_test_phase7 PROPERTIES LABELS "unit" TIMEOUT 120)

add_executable(unit_test_psx_analyze test_psx_analyze.cpp)
target_link_libraries(unit_test_psx_analyze PRIVATE psx_analyzer)
target_compile_features(unit_test_psx_analyze PRIVATE cxx_std_17)
add_test(NAME unit_test_psx_analyze COMMAND unit_test_psx_analyze)
set_tests_properties(unit_test_psx_analyze PROPERTIES LABELS "unit" TIMEOUT 120)

add_executable(unit_test_recomp test_recomp.cpp)
target_link_libraries(unit_test_recomp PRIVATE personarm_core)
target_compile_features(unit_test_recomp PRIVATE cxx_std_17)
add_test(NAME unit_test_recomp COMMAND unit_test_recomp)
set_tests_properties(unit_test_recomp PROPERTIES LABELS "unit" TIMEOUT 120)

add_executable(unit_test_cpu_conformance test_cpu_conformance.cpp)
target_link_libraries(unit_test_cpu_conformance PRIVATE personarm_core)
target_compile_features(unit_test_cpu_conformance PRIVATE cxx_std_17)
add_test(NAME unit_test_cpu_conformance COMMAND unit_test_cpu_conformance)
set_tests_properties(unit_test_cpu_conformance PROPERTIES LABELS "unit" TIMEOUT 120)

add_executable(unit_test_gte test_gte.cpp)
target_link_libraries(unit_test_gte PRIVATE personarm_core)
target_compile_features(unit_test_gte PRIVATE cxx_std_17)
add_test(NAME unit_test_gte COMMAND unit_test_gte)
set_tests_properties(unit_test_gte PROPERTIES LABELS "unit" TIMEOUT 120)
add_executable(unit_test_gpu test_gpu.cpp)
target_link_libraries(unit_test_gpu PRIVATE personarm_core)
target_compile_features(unit_test_gpu PRIVATE cxx_std_17)
add_test(NAME unit_test_gpu COMMAND unit_test_gpu)
set_tests_properties(unit_test_gpu PROPERTIES LABELS "unit" TIMEOUT 120)

add_executable(unit_test_trace test_trace.cpp)
target_link_libraries(unit_test_trace PRIVATE personarm_core)
target_compile_features(unit_test_trace PRIVATE cxx_std_17)
add_test(NAME unit_test_trace COMMAND unit_test_trace)
set_tests_properties(unit_test_trace PROPERTIES LABELS "unit" TIMEOUT 120)

add_executable(unit_test_spu test_spu.cpp)
target_link_libraries(unit_test_spu PRIVATE personarm_core)
target_compile_features(unit_test_spu PRIVATE cxx_std_17)
add_test(NAME unit_test_spu COMMAND unit_test_spu)
set_tests_properties(unit_test_spu PROPERTIES LABELS "unit" TIMEOUT 120)
add_executable(unit_test_cdrom test_cdrom.cpp)
target_link_libraries(unit_test_cdrom PRIVATE personarm_core)
target_compile_features(unit_test_cdrom PRIVATE cxx_std_17)
add_test(NAME unit_test_cdrom COMMAND unit_test_cdrom)
set_tests_properties(unit_test_cdrom PROPERTIES LABELS "unit" TIMEOUT 120)

add_executable(unit_test_dma test_dma.cpp)
target_link_libraries(unit_test_dma PRIVATE personarm_core)
target_compile_features(unit_test_dma PRIVATE cxx_std_17)
add_test(NAME unit_test_dma COMMAND unit_test_dma)
set_tests_properties(unit_test_dma PROPERTIES LABELS "unit" TIMEOUT 120)

add_executable(unit_test_hle_kernel test_hle_kernel.cpp)
target_link_libraries(unit_test_hle_kernel PRIVATE personarm_core)
target_compile_features(unit_test_hle_kernel PRIVATE cxx_std_17)
add_test(NAME unit_test_hle_kernel COMMAND unit_test_hle_kernel)
set_tests_properties(unit_test_hle_kernel PROPERTIES LABELS "unit" TIMEOUT 120)

add_executable(unit_test_engine_bus test_engine_bus.cpp)
target_link_libraries(unit_test_engine_bus PRIVATE personarm_core)
target_compile_features(unit_test_engine_bus PRIVATE cxx_std_17)
add_test(NAME unit_test_engine_bus COMMAND unit_test_engine_bus)
set_tests_properties(unit_test_engine_bus PROPERTIES LABELS "unit" TIMEOUT 120)

add_executable(unit_test_mdec test_mdec.cpp)
target_link_libraries(unit_test_mdec PRIVATE personarm_core)
target_compile_features(unit_test_mdec PRIVATE cxx_std_17)
add_test(NAME unit_test_mdec COMMAND unit_test_mdec)
set_tests_properties(unit_test_mdec PROPERTIES LABELS "unit" TIMEOUT 120)

add_executable(unit_test_xa test_xa.cpp)
target_link_libraries(unit_test_xa PRIVATE personarm_core)
target_compile_features(unit_test_xa PRIVATE cxx_std_17)
add_test(NAME unit_test_xa COMMAND unit_test_xa)
set_tests_properties(unit_test_xa PROPERTIES LABELS "unit" TIMEOUT 120)

add_executable(unit_test_decoder_crosscheck test_decoder_crosscheck.cpp)
target_link_libraries(unit_test_decoder_crosscheck PRIVATE personarm_core)
target_compile_features(unit_test_decoder_crosscheck PRIVATE cxx_std_17)
add_test(NAME unit_test_decoder_crosscheck COMMAND unit_test_decoder_crosscheck)
set_tests_properties(unit_test_decoder_crosscheck PROPERTIES LABELS "unit" TIMEOUT 300)

add_executable(unit_test_host_logic test_host_logic.cpp ${CMAKE_SOURCE_DIR}/src/host/host_logic.cpp)
target_include_directories(unit_test_host_logic PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_features(unit_test_host_logic PRIVATE cxx_std_17)
add_test(NAME unit_test_host_logic COMMAND unit_test_host_logic)
set_tests_properties(unit_test_host_logic PROPERTIES LABELS "unit" TIMEOUT 120)

add_executable(unit_test_host_settings test_host_settings.cpp ${CMAKE_SOURCE_DIR}/src/host/settings.cpp ${CMAKE_SOURCE_DIR}/src/host/host_logic.cpp)
target_link_libraries(unit_test_host_settings PRIVATE personarm_core)
target_include_directories(unit_test_host_settings PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_features(unit_test_host_settings PRIVATE cxx_std_17)
add_test(NAME unit_test_host_settings COMMAND unit_test_host_settings)
set_tests_properties(unit_test_host_settings PROPERTIES LABELS "unit" TIMEOUT 120)

# Gate G2 (synthetic): the synthetic program is written at build time, tools/recomp_gen turns it
# into C++, and the test compares that code against the interpreter.
add_executable(g2_synth_writer g2_synth_writer.cpp)
target_compile_features(g2_synth_writer PRIVATE cxx_std_17)
set(G2_BIN ${CMAKE_CURRENT_BINARY_DIR}/g2_synth.bin)
set(G2_ENTRIES ${CMAKE_CURRENT_BINARY_DIR}/g2_synth.entries)
set(G2_GEN ${CMAKE_CURRENT_BINARY_DIR}/g2_synth_gen.c)
add_custom_command(OUTPUT ${G2_BIN} ${G2_ENTRIES}
    COMMAND g2_synth_writer ${G2_BIN} ${G2_ENTRIES}
    DEPENDS g2_synth_writer)
add_custom_command(OUTPUT ${G2_GEN}
    COMMAND recomp_gen ${G2_BIN} 0x80010000 ${G2_GEN} --entries-file ${G2_ENTRIES} --module g2
    DEPENDS recomp_gen ${G2_BIN} ${G2_ENTRIES})
add_executable(unit_test_recomp_g2 test_recomp_g2.cpp ${G2_GEN})
target_link_libraries(unit_test_recomp_g2 PRIVATE personarm_core)
target_include_directories(unit_test_recomp_g2 PRIVATE ${PROJECT_SOURCE_DIR}/src/recomp/runtime)  # prm_abi.h for the generated C
target_compile_features(unit_test_recomp_g2 PRIVATE cxx_std_17)
add_test(NAME unit_test_recomp_g2 COMMAND unit_test_recomp_g2)
set_tests_properties(unit_test_recomp_g2 PROPERTIES LABELS "unit" TIMEOUT 300)

# Recompiled execution inside the Engine (synthetic): the boot program of recomp_engine_program.h is
# generated at build time like the G2 program and run against the interpreter frame by frame.
add_executable(recomp_engine_writer recomp_engine_writer.cpp)
target_compile_features(recomp_engine_writer PRIVATE cxx_std_17)
set(RENGINE_BIN ${CMAKE_CURRENT_BINARY_DIR}/recomp_engine.bin)
set(RENGINE_ENTRIES ${CMAKE_CURRENT_BINARY_DIR}/recomp_engine.entries)
set(RENGINE_GEN ${CMAKE_CURRENT_BINARY_DIR}/recomp_engine_gen.c)
add_custom_command(OUTPUT ${RENGINE_BIN} ${RENGINE_ENTRIES}
    COMMAND recomp_engine_writer ${RENGINE_BIN} ${RENGINE_ENTRIES}
    DEPENDS recomp_engine_writer)
add_custom_command(OUTPUT ${RENGINE_GEN}
    COMMAND recomp_gen ${RENGINE_BIN} 0x80010000 ${RENGINE_GEN} --entries-file ${RENGINE_ENTRIES} --module rengine
    DEPENDS recomp_gen ${RENGINE_BIN} ${RENGINE_ENTRIES})
# Overlays (synthetic): a resident main and two overlays of one slot, each generated as its own module.
add_executable(recomp_overlay_writer recomp_overlay_writer.cpp)
target_compile_features(recomp_overlay_writer PRIVATE cxx_std_17)
set(ROVL_STEM ${CMAKE_CURRENT_BINARY_DIR}/rovl)
add_custom_command(OUTPUT ${ROVL_STEM}_main.bin ${ROVL_STEM}_main.entries ${ROVL_STEM}_a.bin ${ROVL_STEM}_a.entries
                          ${ROVL_STEM}_b.bin ${ROVL_STEM}_b.entries
    COMMAND recomp_overlay_writer ${ROVL_STEM}
    DEPENDS recomp_overlay_writer)
set(ROVL_GEN)
foreach(_part main:0x80010000 a:0x80040000 b:0x80040000)
    string(REPLACE ":" ";" _pb ${_part})
    list(GET _pb 0 _p)
    list(GET _pb 1 _base)
    add_custom_command(OUTPUT ${ROVL_STEM}_${_p}_gen.c
        COMMAND recomp_gen ${ROVL_STEM}_${_p}.bin ${_base} ${ROVL_STEM}_${_p}_gen.c --entries-file ${ROVL_STEM}_${_p}.entries --module rovl_${_p}
        DEPENDS recomp_gen ${ROVL_STEM}_${_p}.bin ${ROVL_STEM}_${_p}.entries)
    list(APPEND ROVL_GEN ${ROVL_STEM}_${_p}_gen.c)
endforeach()
# The same rengine code as a run-time module library (DLL/.so exporting prm_modules), like the one
# personarm_native builds on the player's PC: the test loads it with recomp::LoadModuleLibrary.
set(RENGINE_REG ${CMAKE_CURRENT_BINARY_DIR}/recomp_engine_registry.c)
add_custom_command(OUTPUT ${RENGINE_REG}
    COMMAND recomp_gen --registry ${RENGINE_REG} rengine
    DEPENDS recomp_gen)
add_library(recomp_engine_modules SHARED ${RENGINE_GEN} ${RENGINE_REG})
target_include_directories(recomp_engine_modules PRIVATE ${PROJECT_SOURCE_DIR}/src/recomp/runtime)
add_executable(unit_test_recomp_engine test_recomp_engine.cpp ${RENGINE_GEN} ${ROVL_GEN})
add_dependencies(unit_test_recomp_engine recomp_engine_modules)  # one writer of RENGINE_GEN at a time
target_link_libraries(unit_test_recomp_engine PRIVATE personarm_core)
target_include_directories(unit_test_recomp_engine PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/src/recomp/runtime)
target_compile_definitions(unit_test_recomp_engine PRIVATE PRM_TEST_MODULE_LIBRARY="$<TARGET_FILE:recomp_engine_modules>")
target_compile_features(unit_test_recomp_engine PRIVATE cxx_std_17)
add_test(NAME unit_test_recomp_engine COMMAND unit_test_recomp_engine)
set_tests_properties(unit_test_recomp_engine PROPERTIES LABELS "unit" TIMEOUT 300)

add_executable(unit_test_native_prep test_native_prep.cpp)
target_link_libraries(unit_test_native_prep PRIVATE native_prep)
add_test(NAME unit_test_native_prep COMMAND unit_test_native_prep)
set_tests_properties(unit_test_native_prep PROPERTIES LABELS "unit" TIMEOUT 60)

add_executable(unit_test_native_cache test_native_cache.cpp)
target_link_libraries(unit_test_native_cache PRIVATE personarm_core)
target_compile_features(unit_test_native_cache PRIVATE cxx_std_17)
add_test(NAME unit_test_native_cache COMMAND unit_test_native_cache)
set_tests_properties(unit_test_native_cache PROPERTIES LABELS "unit" TIMEOUT 60)

add_executable(unit_test_frame_interp test_frame_interp.cpp)
target_link_libraries(unit_test_frame_interp PRIVATE personarm_core)
target_compile_features(unit_test_frame_interp PRIVATE cxx_std_17)
add_test(NAME unit_test_frame_interp COMMAND unit_test_frame_interp)
set_tests_properties(unit_test_frame_interp PROPERTIES LABELS "unit" TIMEOUT 120)

if(TARGET SDL3::SDL3)  # host GPU renderer (-DPRM_WITH_SDL3=ON); skips itself without a GPU device
    add_executable(unit_test_gpu_renderer test_gpu_renderer.cpp ${PROJECT_SOURCE_DIR}/src/rendering/gpu_renderer.cpp)
    target_link_libraries(unit_test_gpu_renderer PRIVATE personarm_core prm_gpu_device SDL3::SDL3)
    if(TARGET prm_gpu_shaders)
        target_link_libraries(unit_test_gpu_renderer PRIVATE prm_gpu_shaders)
    endif()
    target_compile_features(unit_test_gpu_renderer PRIVATE cxx_std_17)
    if(WIN32)
        add_custom_command(TARGET unit_test_gpu_renderer POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_RUNTIME_DLLS:unit_test_gpu_renderer> $<TARGET_FILE_DIR:unit_test_gpu_renderer>
            COMMAND_EXPAND_LISTS)
    endif()
    add_test(NAME unit_test_gpu_renderer COMMAND unit_test_gpu_renderer)
    set_tests_properties(unit_test_gpu_renderer PROPERTIES LABELS "unit" TIMEOUT 120)
endif()

add_executable(unit_test_memcard test_memcard.cpp)
target_link_libraries(unit_test_memcard PRIVATE personarm_core)
target_compile_features(unit_test_memcard PRIVATE cxx_std_17)
add_test(NAME unit_test_memcard COMMAND unit_test_memcard)
set_tests_properties(unit_test_memcard PROPERTIES LABELS "unit" TIMEOUT 120)

add_executable(unit_test_texture_hook test_texture_hook.cpp)
target_link_libraries(unit_test_texture_hook PRIVATE personarm_core)
target_compile_features(unit_test_texture_hook PRIVATE cxx_std_17)
add_test(NAME unit_test_texture_hook COMMAND unit_test_texture_hook)
set_tests_properties(unit_test_texture_hook PROPERTIES LABELS "unit" TIMEOUT 120)

add_executable(unit_test_controller_glyphs test_controller_glyphs.cpp)
target_link_libraries(unit_test_controller_glyphs PRIVATE personarm_core)
target_compile_features(unit_test_controller_glyphs PRIVATE cxx_std_17)
add_test(NAME unit_test_controller_glyphs COMMAND unit_test_controller_glyphs)
set_tests_properties(unit_test_controller_glyphs PROPERTIES LABELS "unit" TIMEOUT 120)

add_executable(unit_test_gameplay_patches test_gameplay_patches.cpp)
target_link_libraries(unit_test_gameplay_patches PRIVATE personarm_core)
target_compile_features(unit_test_gameplay_patches PRIVATE cxx_std_17)
add_test(NAME unit_test_gameplay_patches COMMAND unit_test_gameplay_patches)
set_tests_properties(unit_test_gameplay_patches PROPERTIES LABELS "unit" TIMEOUT 120)

add_executable(unit_test_resolution_scale test_resolution_scale.cpp ${CMAKE_SOURCE_DIR}/src/host/host_logic.cpp)
target_link_libraries(unit_test_resolution_scale PRIVATE personarm_core)
target_include_directories(unit_test_resolution_scale PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_features(unit_test_resolution_scale PRIVATE cxx_std_17)
add_test(NAME unit_test_resolution_scale COMMAND unit_test_resolution_scale)
set_tests_properties(unit_test_resolution_scale PROPERTIES LABELS "unit" TIMEOUT 120)

add_executable(unit_test_p2text test_p2text.cpp)
target_link_libraries(unit_test_p2text PRIVATE p2text_lib)
target_compile_features(unit_test_p2text PRIVATE cxx_std_17)
add_test(NAME unit_test_p2text COMMAND unit_test_p2text)
set_tests_properties(unit_test_p2text PROPERTIES LABELS "unit" TIMEOUT 120)

add_executable(unit_test_file_mods test_file_mods.cpp)
target_link_libraries(unit_test_file_mods PRIVATE personarm_core)
target_compile_features(unit_test_file_mods PRIVATE cxx_std_17)
add_test(NAME unit_test_file_mods COMMAND unit_test_file_mods)
set_tests_properties(unit_test_file_mods PROPERTIES LABELS "unit" TIMEOUT 120)

add_executable(unit_test_save_state test_save_state.cpp)
target_link_libraries(unit_test_save_state PRIVATE personarm_core)
target_compile_features(unit_test_save_state PRIVATE cxx_std_17)
add_test(NAME unit_test_save_state COMMAND unit_test_save_state)
set_tests_properties(unit_test_save_state PROPERTIES LABELS "unit" TIMEOUT 120)

# Harness map warp (docs/MAP_TOUR.md): argument parsing of --warp-map / --poke-at, checked through the CLI
# before any disc is opened (a bad value is refused; a good one gets as far as the missing disc).
add_test(NAME cli_warp_map_bad COMMAND personarm --boot no_such_disc.cue --warp-map 12:zz)
set_tests_properties(cli_warp_map_bad PROPERTIES LABELS "unit" TIMEOUT 30 PASS_REGULAR_EXPRESSION "--warp-map needs")
add_test(NAME cli_warp_map_ok COMMAND personarm --boot no_such_disc.cue --warp-map 0x0B:0x9D --warp-at 100)
set_tests_properties(cli_warp_map_ok PROPERTIES LABELS "unit" TIMEOUT 30 PASS_REGULAR_EXPRESSION "cannot boot"
                     FAIL_REGULAR_EXPRESSION "needs")
add_test(NAME cli_poke_at_bad COMMAND personarm --boot no_such_disc.cue --poke-at 10 8007E341=1:2)
set_tests_properties(cli_poke_at_bad PROPERTIES LABELS "unit" TIMEOUT 30 PASS_REGULAR_EXPRESSION "--poke-at needs")
add_test(NAME cli_poke_at_ok COMMAND personarm --boot no_such_disc.cue --poke-at 10 8007E340=9D:2)
set_tests_properties(cli_poke_at_ok PROPERTIES LABELS "unit" TIMEOUT 30 PASS_REGULAR_EXPRESSION "cannot boot"
                     FAIL_REGULAR_EXPRESSION "needs")

add_executable(unit_test_ctr test_ctr.cpp)
target_link_libraries(unit_test_ctr PRIVATE personarm_ctr_lib ${CMAKE_DL_LIBS})
target_compile_definitions(unit_test_ctr PRIVATE PERSONARM_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
add_test(NAME unit_test_ctr COMMAND unit_test_ctr)
set_tests_properties(unit_test_ctr PROPERTIES LABELS "unit" TIMEOUT 120)
add_executable(unit_test_ctr_camera test_ctr_camera.cpp)
target_link_libraries(unit_test_ctr_camera PRIVATE personarm_ctr_lib)
add_test(NAME unit_test_ctr_camera COMMAND unit_test_ctr_camera)
set_tests_properties(unit_test_ctr_camera PROPERTIES LABELS "unit" TIMEOUT 60)
add_executable(unit_test_ctr_runtime test_ctr_runtime.cpp)
target_link_libraries(unit_test_ctr_runtime PRIVATE personarm_ctr_lib)
add_test(NAME unit_test_ctr_runtime COMMAND unit_test_ctr_runtime)
set_tests_properties(unit_test_ctr_runtime PROPERTIES LABELS "unit" TIMEOUT 60)
add_executable(unit_test_ctr_state test_ctr_state.cpp)
target_link_libraries(unit_test_ctr_state PRIVATE personarm_ctr_lib)
add_test(NAME unit_test_ctr_state COMMAND unit_test_ctr_state)
set_tests_properties(unit_test_ctr_state PROPERTIES LABELS "unit" TIMEOUT 60)
add_executable(unit_test_ctr_interpreter test_ctr_interpreter.cpp)
target_link_libraries(unit_test_ctr_interpreter PRIVATE personarm_ctr_lib)
add_test(NAME unit_test_ctr_interpreter COMMAND unit_test_ctr_interpreter)
set_tests_properties(unit_test_ctr_interpreter PROPERTIES LABELS "unit" TIMEOUT 60)
add_executable(unit_test_ctr_audio test_ctr_audio.cpp)
target_link_libraries(unit_test_ctr_audio PRIVATE personarm_ctr_lib)
add_test(NAME unit_test_ctr_audio COMMAND unit_test_ctr_audio)
set_tests_properties(unit_test_ctr_audio PROPERTIES LABELS "unit" TIMEOUT 60)
add_executable(unit_test_ctr_gpu test_ctr_gpu.cpp)
target_link_libraries(unit_test_ctr_gpu PRIVATE personarm_ctr_lib)
add_test(NAME unit_test_ctr_gpu COMMAND unit_test_ctr_gpu)
set_tests_properties(unit_test_ctr_gpu PROPERTIES LABELS "unit" TIMEOUT 60)
add_executable(unit_test_ctr_shader test_ctr_shader.cpp)
target_link_libraries(unit_test_ctr_shader PRIVATE personarm_ctr_lib)
add_test(NAME unit_test_ctr_shader COMMAND unit_test_ctr_shader)
set_tests_properties(unit_test_ctr_shader PROPERTIES LABELS "unit" TIMEOUT 60)
if(TARGET personarm_ctr_gpu)  # the 3DS GPU renderer (-DPRM_WITH_SDL3=ON); its GPU part skips itself without a device
    add_executable(unit_test_ctr_gpu_renderer test_ctr_gpu_renderer.cpp)
    target_link_libraries(unit_test_ctr_gpu_renderer PRIVATE personarm_ctr_gpu)
    if(WIN32)
        add_custom_command(TARGET unit_test_ctr_gpu_renderer POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_RUNTIME_DLLS:unit_test_ctr_gpu_renderer> $<TARGET_FILE_DIR:unit_test_ctr_gpu_renderer>
            COMMAND_EXPAND_LISTS)
    endif()
    add_test(NAME unit_test_ctr_gpu_renderer COMMAND unit_test_ctr_gpu_renderer)
    set_tests_properties(unit_test_ctr_gpu_renderer PROPERTIES LABELS "unit" TIMEOUT 120)
endif()
if(TARGET SDL3::SDL3)  # personarm_ctr run's sound and window teardown, on SDL's dummy drivers
    add_executable(unit_test_ctr_teardown test_ctr_teardown.cpp)
    target_link_libraries(unit_test_ctr_teardown PRIVATE SDL3::SDL3)
    target_include_directories(unit_test_ctr_teardown PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/tools/personarm_ctr)
    target_compile_definitions(unit_test_ctr_teardown PRIVATE PRM_HAVE_SDL3)
    target_compile_features(unit_test_ctr_teardown PRIVATE cxx_std_17)
    if(WIN32)
        add_custom_command(TARGET unit_test_ctr_teardown POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_RUNTIME_DLLS:unit_test_ctr_teardown> $<TARGET_FILE_DIR:unit_test_ctr_teardown>
            COMMAND_EXPAND_LISTS)
    endif()
    add_test(NAME unit_test_ctr_teardown COMMAND unit_test_ctr_teardown)
    set_tests_properties(unit_test_ctr_teardown PROPERTIES LABELS "unit" TIMEOUT 60)
endif()
add_executable(unit_test_ctr_texture_pack test_ctr_texture_pack.cpp)
target_link_libraries(unit_test_ctr_texture_pack PRIVATE personarm_ctr_lib)
add_test(NAME unit_test_ctr_texture_pack COMMAND unit_test_ctr_texture_pack)
set_tests_properties(unit_test_ctr_texture_pack PROPERTIES LABELS "unit" TIMEOUT 60)
add_executable(unit_test_ctr_settings test_ctr_settings.cpp ${CMAKE_SOURCE_DIR}/src/host/host_logic.cpp)
target_include_directories(unit_test_ctr_settings PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(unit_test_ctr_settings PRIVATE personarm_ctr_lib)
target_compile_definitions(unit_test_ctr_settings PRIVATE PRM_CTR_CONTROLS_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/ctr_controls.toml")
add_test(NAME unit_test_ctr_settings COMMAND unit_test_ctr_settings)
set_tests_properties(unit_test_ctr_settings PROPERTIES LABELS "unit" TIMEOUT 60)

# Achievements (src/achievements, docs/ACHIEVEMENTS.md): the shipped definitions, the unlock store, detectors, toast.
add_executable(unit_test_achievements test_achievements.cpp)
target_link_libraries(unit_test_achievements PRIVATE personarm_achievements)
target_compile_definitions(unit_test_achievements PRIVATE PRM_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME unit_test_achievements COMMAND unit_test_achievements)
set_tests_properties(unit_test_achievements PROPERTIES LABELS "unit" TIMEOUT 60)

# The release's file rules (scripts/check-release-files.*): synthetic files, no game data.
if(WIN32)
    add_test(NAME unit_test_release_files COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File ${PROJECT_SOURCE_DIR}/scripts/check-release-files.test.ps1)
else()
    add_test(NAME unit_test_release_files COMMAND bash ${PROJECT_SOURCE_DIR}/scripts/check-release-files.test.sh)
endif()
set_tests_properties(unit_test_release_files PROPERTIES LABELS "unit" TIMEOUT 120)

# The in-game menu both hosts share (src/ui/ingame_menu.h) and each host's pages: logic, and drawn headlessly by SDL's
# software renderer (PRM_MENU_SHOTS=<dir> writes the pages as PNGs).
add_executable(unit_test_ingame_menu test_ingame_menu.cpp ${CMAKE_SOURCE_DIR}/src/host/ingame_pages.cpp ${CMAKE_SOURCE_DIR}/src/host/settings.cpp
    ${CMAKE_SOURCE_DIR}/src/host/host_logic.cpp ${CMAKE_SOURCE_DIR}/tools/personarm_ctr/menu_pages.cpp)
target_link_libraries(unit_test_ingame_menu PRIVATE personarm_ui personarm_ctr_lib personarm_core)
target_include_directories(unit_test_ingame_menu PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/tools/personarm_ctr)
add_test(NAME unit_test_ingame_menu COMMAND unit_test_ingame_menu)
set_tests_properties(unit_test_ingame_menu PROPERTIES LABELS "unit" TIMEOUT 60)
if(TARGET SDL3::SDL3)
    add_executable(unit_test_ingame_menu_render test_ingame_menu_render.cpp ${CMAKE_SOURCE_DIR}/src/ui/ingame_menu_sdl.cpp
        ${CMAKE_SOURCE_DIR}/src/host/ingame_pages.cpp ${CMAKE_SOURCE_DIR}/src/host/settings.cpp ${CMAKE_SOURCE_DIR}/src/host/host_logic.cpp
        ${CMAKE_SOURCE_DIR}/tools/personarm_ctr/menu_pages.cpp)
    target_link_libraries(unit_test_ingame_menu_render PRIVATE personarm_ui personarm_achievements personarm_ctr_lib personarm_core SDL3::SDL3)
    target_include_directories(unit_test_ingame_menu_render PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/tools/personarm_ctr)
    add_test(NAME unit_test_ingame_menu_render COMMAND unit_test_ingame_menu_render)
    set_tests_properties(unit_test_ingame_menu_render PROPERTIES LABELS "unit" TIMEOUT 60)
    if(WIN32)
        add_custom_command(TARGET unit_test_ingame_menu_render POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_RUNTIME_DLLS:unit_test_ingame_menu_render> $<TARGET_FILE_DIR:unit_test_ingame_menu_render>
            COMMAND_EXPAND_LISTS)
    endif()
endif()
