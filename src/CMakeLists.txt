# ───────────────────────────────────────────────────────────────────────
# src/ CMakeLists.txt
# PersonaRM - Native Launcher & Port Engine
# ───────────────────────────────────────────────────────────────────────

# Subsystem source collections
set(LAUNCHER_SOURCES
    launcher/launcher.cpp
    launcher/launcher.h
    launcher/config_io.cpp
    launcher/config_io.h
    launcher/portal.cpp
    launcher/portal.h
)

set(CORE_SOURCES
    core/memory_manager.cpp
    core/memory_manager.h
    core/logger.cpp
    core/logger.h
    core/json_lite.cpp
    core/json_lite.h
    core/hash.h
    core/state_io.h
    core/sampling_profiler.h
    core/sampling_profiler.cpp
    recomp/mips_decode.h
    recomp/mips_decode.cpp
    recomp/cfg.h
    recomp/cfg.cpp
    recomp/codegen.h
    recomp/codegen.cpp
    recomp/runtime/recomp_runtime.h
    recomp/runtime/recomp_runtime.cpp
    recomp/runtime/prm_abi.h
    recomp/runtime/module_loader.h
    recomp/runtime/module_loader.cpp
    recomp/runtime/native_cache.h
    recomp/runtime/native_cache.cpp
    core/save_manager.cpp
    core/save_manager.h
    trace/trace.cpp
    trace/trace.h
)

set(INPUT_SOURCES
    input/input_manager.cpp
    input/input_manager.h
    input/input_profile.cpp
    input/input_profile.h
    input/mouse_navigation.cpp
    input/mouse_navigation.h
)

set(AUDIO_SOURCES
    audio/audio_system.cpp
    audio/audio_system.h
    audio/vag_decoder.cpp
    audio/vag_decoder.h
    audio/spu_emulator.cpp
    audio/spu_emulator.h
    audio/xa_adpcm.cpp
    audio/xa_adpcm.h
)
set(CPU_SOURCES
    cpu/cpu_context.cpp
    cpu/cpu_context.h
    cpu/gte.cpp
    cpu/gte.h
)
set(LOADER_SOURCES
    loader/disc_reader.cpp
    loader/disc_reader.h
    loader/tim_parser.cpp
    loader/tim_parser.h
    loader/png_codec.cpp
    loader/png_codec.h
    loader/ps1_bios_hle.cpp
    loader/ps1_bios_hle.h
    loader/exe_loader.cpp
    loader/exe_loader.h
    loader/str_demuxer.cpp
    loader/str_demuxer.h
)
set(RENDERING_SOURCES
    rendering/renderer.cpp
    rendering/renderer.h
    rendering/texture_override.cpp
    rendering/texture_override.h
    rendering/vram_texture_hook.cpp
    rendering/vram_texture_hook.h
    rendering/controller_glyphs.cpp
    rendering/controller_glyphs.h
    rendering/ps1_gpu.cpp
    rendering/ps1_gpu.h
    rendering/frame_interp.cpp
    rendering/frame_interp.h
    rendering/window_context.cpp
    rendering/window_context.h
    rendering/gl_renderer.cpp
    rendering/gl_renderer.h
    rendering/mdec_decoder.cpp
    rendering/mdec_decoder.h
    rendering/movie_enhancer.cpp
    rendering/movie_enhancer.h
    rendering/bs_decoder.cpp
    rendering/bs_decoder.h
)
set(HW_SOURCES
    hw/cdrom.cpp
    hw/cdrom.h
    hw/dma.cpp
    hw/dma.h
    hw/mdec.cpp
    hw/mdec.h
)
set(ENGINE_SOURCES
    engine/engine.cpp
    engine/engine.h
    engine/file_mods.cpp
    engine/file_mods.h
    engine/gameplay_patches.cpp
    engine/gameplay_patches.h
)

# ───────────────────────────────────────────────────────────────────────
# Core Engine Static Library: personarm_core
# ───────────────────────────────────────────────────────────────────────

add_library(personarm_core STATIC
    ${LAUNCHER_SOURCES}
    ${CORE_SOURCES}
    ${INPUT_SOURCES}
    ${AUDIO_SOURCES}
    ${CPU_SOURCES}
    ${LOADER_SOURCES}
    ${RENDERING_SOURCES}
    ${ENGINE_SOURCES}
    ${HW_SOURCES}
)


target_include_directories(personarm_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_compile_features(personarm_core PUBLIC cxx_std_17)
target_link_libraries(personarm_core PUBLIC ${CMAKE_DL_LIBS})  # module_loader: dlopen
if(WIN32)
    target_link_libraries(personarm_core PRIVATE dbghelp psapi)  # sampling_profiler: stack symbols
endif()
include(${PROJECT_SOURCE_DIR}/cmake/libchdr.cmake)
target_link_libraries(personarm_core PRIVATE chdr-static)  # DiscReader: .chd images

# Save states record the build that wrote them (Engine::BuildId; another build loads with a warning).
# shortcut: the commit is read at configure time, so a rebuild after a new commit keeps the old id
# until CMake reruns; upgrade to a configure_file regenerated every build if that bites.
execute_process(COMMAND git rev-parse --short=12 HEAD WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
                OUTPUT_VARIABLE PRM_GIT_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT PRM_GIT_COMMIT)
    set(PRM_GIT_COMMIT "dev")
endif()
set_source_files_properties(engine/engine.cpp PROPERTIES
    COMPILE_DEFINITIONS "PRM_BUILD_ID=\"${PROJECT_VERSION}-${PRM_GIT_COMMIT}\"")

if(MSVC)
    target_compile_options(personarm_core PRIVATE /W4)
    target_compile_definitions(personarm_core PUBLIC _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_WARNINGS NOMINMAX)
else()
    target_compile_options(personarm_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

# 3DS (CTR) cartridge reader: docs/CTR_ROADMAP.md. Separate from personarm_core; nothing PS1 uses it.
# ctr/recomp.h (C for the on-device compiler) is embedded as bytes; the recompiler's pin is compiled in for
# prepare's cache key. libtcc is linked in tools/CMakeLists.txt, where cmake/TinyCC.cmake defines it.
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/ctr/recomp.h _ctr_recomp_hex HEX)
string(REGEX REPLACE "(..)" "0x\\1," _ctr_recomp_bytes "${_ctr_recomp_hex}")
file(STRINGS ${PROJECT_SOURCE_DIR}/games/smt4/Cargo.toml _ctr_pin REGEX "^recompiler-commit")
string(REGEX MATCH "\"([0-9a-f]+)\"" _ctr_pin "${_ctr_pin}")
set(_ctr_pin "${CMAKE_MATCH_1}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/ctr/recomp.h ${PROJECT_SOURCE_DIR}/games/smt4/Cargo.toml)
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/ctr_recomp_h.cpp CONTENT
    "// ctr/recomp.h and the recompiler's commit (generated by CMake).\nnamespace personarm::ctr {\nextern const unsigned char kRecompHeader[] = {${_ctr_recomp_bytes}0};\nextern const char kRecompilerCommit[] = \"${_ctr_pin}\";\n}\n")
# The in-game menu both game hosts share (ui/ingame_menu.h): pure logic, no SDL; its SDL side is compiled into each host.
add_library(personarm_ui STATIC ui/ingame_menu.cpp ui/ingame_menu.h)
target_include_directories(personarm_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(personarm_ui PUBLIC cxx_std_17)
# Achievements both game hosts share (achievements/achievements.h, docs/ACHIEVEMENTS.md): no SDL either.
add_library(personarm_achievements STATIC achievements/achievements.cpp achievements/achievements.h)
target_link_libraries(personarm_achievements PUBLIC personarm_ui personarm_core)

add_library(personarm_ctr_lib STATIC ctr/cartridge.cpp ctr/cartridge.h ctr/prepare.cpp ctr/prepare.h ctr/settings.cpp ctr/settings.h ctr/camera.cpp ctr/camera.h ${CMAKE_CURRENT_BINARY_DIR}/ctr_recomp_h.cpp
    ctr/runtime/abi.h ctr/runtime/memory.h ctr/runtime/memory.cpp ctr/runtime/runtime.h ctr/runtime/kernel.cpp
    ctr/runtime/services.cpp ctr/runtime/fs.cpp ctr/runtime/hid.cpp ctr/runtime/y2r.cpp ctr/runtime/loader.cpp ctr/runtime/interpreter.h ctr/runtime/interpreter.cpp
    ctr/runtime/dsp.cpp ctr/audio/dsp_hle.h ctr/audio/dsp_hle.cpp
    ctr/state.h ctr/state.cpp ctr/runtime/gsp.cpp ctr/gpu/pica.h ctr/gpu/pica.cpp ctr/gpu/lighting.cpp ctr/gpu/shader.cpp ctr/gpu/texture.cpp ctr/gpu/texture_pack.h
    ctr/gpu/texture_pack.cpp)
target_include_directories(personarm_ctr_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(personarm_ctr_lib PUBLIC ${CMAKE_DL_LIBS})  # the runtime loads the prepared library
target_link_libraries(personarm_ctr_lib PUBLIC personarm_core)  # texture packs: the PNG reader and JSON
target_compile_features(personarm_ctr_lib PUBLIC cxx_std_17)
if(MSVC)
    target_compile_options(personarm_ctr_lib PRIVATE /W4)
    target_compile_definitions(personarm_ctr_lib PUBLIC _CRT_SECURE_NO_WARNINGS NOMINMAX)
else()
    target_compile_options(personarm_ctr_lib PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ───────────────────────────────────────────────────────────────────────
# Main Executable: personarm (PersonaRM Launcher & Runtime)
# ───────────────────────────────────────────────────────────────────────

add_executable(personarm
    main.cpp
)

target_link_libraries(personarm PRIVATE
    personarm_core
)

# Recompiled game code linked at build time (developers, local only). Generated .c files come from
# personarm_native --emit-c or tools/recomp_gen and must stay outside the repository; default builds,
# CI and releases link the empty registry (players get the same code built on their PC as a DLL,
# recomp/runtime/module_loader.h). One library, linked by personarm and personarm_sdl.
add_library(personarm_recomp_modules STATIC)
target_link_libraries(personarm_recomp_modules PUBLIC personarm_core)
set(PRM_RECOMP_GENERATED_DIR "" CACHE PATH "Directory (outside the repo) with generated C, one <module>.c per module")
if(PRM_RECOMP_GENERATED_DIR)
    get_filename_component(_prm_gen_dir "${PRM_RECOMP_GENERATED_DIR}" ABSOLUTE)
    string(FIND "${_prm_gen_dir}/" "${CMAKE_SOURCE_DIR}/" _prm_gen_pos)
    if(_prm_gen_pos EQUAL 0)
        message(FATAL_ERROR "PRM_RECOMP_GENERATED_DIR must be outside the repository (generated game code is never committed)")
    endif()
    file(GLOB _prm_gen_sources CONFIGURE_DEPENDS "${_prm_gen_dir}/*.c")
    if(NOT _prm_gen_sources)
        message(FATAL_ERROR "PRM_RECOMP_GENERATED_DIR=${_prm_gen_dir} has no .c files (regenerate older .cpp output)")
    endif()
    set(_prm_registry "${CMAKE_CURRENT_BINARY_DIR}/recomp_generated_registry.cpp")
    set(_decl "")
    set(_list "")
    foreach(_src ${_prm_gen_sources})
        get_filename_component(_mod "${_src}" NAME_WE)
        string(APPEND _decl "extern \"C\" const prm_module kRecompModule_${_mod};\n")
        string(APPEND _list "FromAbi(&kRecompModule_${_mod}), ")
    endforeach()
    file(CONFIGURE OUTPUT "${_prm_registry}" CONTENT
        "// Generated by CMake from PRM_RECOMP_GENERATED_DIR. Do not edit.\n#include \"recomp/runtime/generated_modules.h\"\n${_decl}\nnamespace personarm::recomp {\nstd::vector<const Module*> GeneratedModules() { return {${_list}}; }\n}\n")
    target_sources(personarm_recomp_modules PRIVATE ${_prm_gen_sources} "${_prm_registry}")
    target_include_directories(personarm_recomp_modules PRIVATE recomp/runtime)  # prm_abi.h
    # Generated code: big functions full of labels; warnings there are noise.
    set_source_files_properties(${_prm_gen_sources} PROPERTIES COMPILE_OPTIONS "$<IF:$<C_COMPILER_ID:MSVC>,/W0;/bigobj,-w>")
    message(STATUS "Recompiled modules linked into personarm: ${_prm_gen_sources}")
else()
    target_sources(personarm_recomp_modules PRIVATE recomp/runtime/generated_modules_none.cpp)
endif()
target_link_libraries(personarm PRIVATE personarm_recomp_modules)

target_compile_features(personarm PRIVATE cxx_std_17)

if(MSVC)
    target_compile_options(personarm PRIVATE /W4)
    target_compile_definitions(personarm PRIVATE _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_WARNINGS NOMINMAX)
else()
    target_compile_options(personarm PRIVATE -Wall -Wextra -Wpedantic)
endif()

install(TARGETS personarm
    RUNTIME DESTINATION bin
)

# ───────────────────────────────────────────────────────────────────────
# SDL3 host: personarm_sdl (optional, -DPRM_WITH_SDL3=ON)
# ───────────────────────────────────────────────────────────────────────

if(PRM_WITH_SDL3)
    find_package(SDL3 CONFIG QUIET)
    if(NOT SDL3_FOUND)
        message(STATUS "SDL3 not found: fetching release-3.4.18 (zlib license)")
        include(FetchContent)
        set(SDL_SHARED ON CACHE BOOL "" FORCE)
        set(SDL_STATIC OFF CACHE BOOL "" FORCE)
        set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(SDL3
            GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
            GIT_TAG release-3.4.18
            GIT_SHALLOW TRUE)
        FetchContent_MakeAvailable(SDL3)
    endif()

    # What both host GPU renderers share (rendering/gpu_device.h), and the 3DS one (ctr/gpu/pica_gpu.h).
    add_library(prm_gpu_device STATIC rendering/gpu_device.cpp rendering/gpu_device.h)
    target_include_directories(prm_gpu_device PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(prm_gpu_device PUBLIC SDL3::SDL3)
    target_compile_features(prm_gpu_device PUBLIC cxx_std_17)
    add_library(personarm_ctr_gpu STATIC ctr/gpu/pica_gpu.cpp ctr/gpu/pica_gpu.h)
    target_link_libraries(personarm_ctr_gpu PUBLIC personarm_ctr_lib prm_gpu_device)
    if(MSVC)
        target_compile_options(personarm_ctr_gpu PRIVATE /W4)
    else()
        target_compile_options(personarm_ctr_gpu PRIVATE -Wall -Wextra -Wpedantic)
    endif()

    add_executable(personarm_sdl
        host/sdl_main.cpp
        host/host_logic.cpp
        host/host_logic.h
        host/settings.cpp
        host/settings.h
        host/ingame_pages.cpp
        host/ingame_pages.h
        ui/ingame_menu_sdl.cpp
        ui/ingame_menu_sdl.h
        rendering/gpu_renderer.cpp
        rendering/gpu_renderer.h
    )
    target_link_libraries(personarm_sdl PRIVATE personarm_core personarm_recomp_modules personarm_ui personarm_achievements prm_gpu_device SDL3::SDL3)

    # Controller glyphs: the vendored Kenney PNGs (CC0) embedded as a generated header.
    set(glyph_dir ${CMAKE_BINARY_DIR}/generated/controller_glyphs)
    file(GLOB glyph_pngs CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/third_party/kenney-input-prompts/*.png)
    add_custom_command(OUTPUT ${glyph_dir}/glyph_data.h
        COMMAND ${CMAKE_COMMAND} -E make_directory ${glyph_dir}
        COMMAND ${CMAKE_COMMAND} -DSRC=${PROJECT_SOURCE_DIR}/third_party/kenney-input-prompts -DOUT=${glyph_dir}/glyph_data.h
                -P ${PROJECT_SOURCE_DIR}/cmake/embed_glyphs.cmake
        DEPENDS ${glyph_pngs} ${PROJECT_SOURCE_DIR}/cmake/embed_glyphs.cmake
        COMMENT "Controller glyphs: PNG -> header")
    target_sources(personarm_sdl PRIVATE ${glyph_dir}/glyph_data.h)
    target_include_directories(personarm_sdl PRIVATE ${glyph_dir})

    # GPU renderers' HLSL compiled at build time: SPIR-V for Vulkan, DXBC for D3D12 with the Windows SDK's fxc.
    # Without glslangValidator (apt: glslang-tools) --renderer gpu falls back to software; without fxc Windows
    # compiles the HLSL at every start (about 18 s for the 3DS pixel shader).
    if(WIN32)
        find_program(PRM_FXC fxc HINTS
            "$ENV{ProgramFiles\(x86\)}/Windows Kits/10/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64"
            "$ENV{WindowsSdkVerBinPath}/x64")
        set(shader_tool -DFXC=${PRM_FXC})
        set(have_shader_tool ${PRM_FXC})
    else()
        find_program(GLSLANG_VALIDATOR glslangValidator)
        set(shader_tool -DGLSLANG=${GLSLANG_VALIDATOR})
        set(have_shader_tool ${GLSLANG_VALIDATOR})
    endif()
    if(have_shader_tool)
        set(spirv_dir ${CMAKE_BINARY_DIR}/generated/gpu_spirv)
        add_custom_command(OUTPUT ${spirv_dir}/gpu_spirv.h
            COMMAND ${CMAKE_COMMAND} -E make_directory ${spirv_dir}
            COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/rendering/gpu_renderer.cpp -DOUT=${spirv_dir}
                    ${shader_tool} -P ${PROJECT_SOURCE_DIR}/cmake/gpu_spirv.cmake
            DEPENDS rendering/gpu_renderer.cpp ${PROJECT_SOURCE_DIR}/cmake/gpu_spirv.cmake
            COMMENT "GPU renderer shaders: HLSL -> SPIR-V")
        add_custom_target(prm_gpu_spirv DEPENDS ${spirv_dir}/gpu_spirv.h)
        add_library(prm_gpu_shaders INTERFACE)
        target_include_directories(prm_gpu_shaders INTERFACE ${spirv_dir})
        target_compile_definitions(prm_gpu_shaders INTERFACE PRM_GPU_SPIRV)
        add_dependencies(prm_gpu_shaders prm_gpu_spirv)
        target_link_libraries(personarm_sdl PRIVATE prm_gpu_shaders)
        set(pica_spirv_dir ${CMAKE_BINARY_DIR}/generated/pica_spirv)
        set(pica_shaders "kShaderVs,vert,kShaderPs,frag,kShaderBlitVs,vert,kShaderBlitPs,frag,kShaderBlitDepthPs,frag")  # commas: a shell splits at semicolons
        add_custom_command(OUTPUT ${pica_spirv_dir}/pica_spirv.h
            COMMAND ${CMAKE_COMMAND} -E make_directory ${pica_spirv_dir}
            COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/ctr/gpu/pica_gpu.cpp -DOUT=${pica_spirv_dir}
                    "-DSHADERS=${pica_shaders}" -DHEADER=pica_spirv.h
                    ${shader_tool} -P ${PROJECT_SOURCE_DIR}/cmake/gpu_spirv.cmake
            DEPENDS ctr/gpu/pica_gpu.cpp ${PROJECT_SOURCE_DIR}/cmake/gpu_spirv.cmake
            COMMENT "3DS GPU renderer shaders: HLSL -> SPIR-V")
        add_custom_target(prm_pica_spirv DEPENDS ${pica_spirv_dir}/pica_spirv.h)
        add_dependencies(personarm_ctr_gpu prm_pica_spirv)
        target_include_directories(personarm_ctr_gpu PRIVATE ${pica_spirv_dir})
        target_compile_definitions(personarm_ctr_gpu PRIVATE PRM_GPU_SPIRV)
    else()
        message(STATUS "no shader compiler (glslangValidator / fxc): shaders compiled at run time on Windows, else --renderer gpu falls back to software")
    endif()
    if(MSVC)
        target_compile_options(personarm_sdl PRIVATE /W4)
    else()
        target_compile_options(personarm_sdl PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    if(WIN32)
        # Put SDL3.dll next to the executable.
        add_custom_command(TARGET personarm_sdl POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_RUNTIME_DLLS:personarm_sdl> $<TARGET_FILE_DIR:personarm_sdl>
            COMMAND_EXPAND_LISTS)
    endif()
    install(TARGETS personarm_sdl RUNTIME DESTINATION bin)

    # Optional launcher (Rust, docs/LAUNCHER.md): `cmake --build . --target launcher` builds it with cargo
    # and copies it next to personarm_sdl. Not part of ALL, so the C++ build never needs Rust.
    find_program(CARGO_EXECUTABLE cargo HINTS "$ENV{USERPROFILE}/.cargo/bin" "$ENV{HOME}/.cargo/bin")
    if(CARGO_EXECUTABLE)
        add_custom_target(launcher
            COMMAND ${CARGO_EXECUTABLE} build --release --manifest-path ${CMAKE_SOURCE_DIR}/launcher/Cargo.toml
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${CMAKE_SOURCE_DIR}/launcher/target/release/PersonaRM${CMAKE_EXECUTABLE_SUFFIX} $<TARGET_FILE_DIR:personarm_sdl>
            COMMENT "Building the launcher with cargo")
        add_dependencies(launcher personarm_sdl)
    endif()
endif()

# ───────────────────────────────────────────────────────────────────────
# Static Analysis Target
# ───────────────────────────────────────────────────────────────────────

if(EXISTS "${CMAKE_SOURCE_DIR}/cmake/modules/StaticAnalysis.cmake")
    include(${CMAKE_SOURCE_DIR}/cmake/modules/StaticAnalysis.cmake)
endif()
