# libchdr (BSD-3-Clause) reads .chd disc images (MAME's compressed hunks) in DiscReader. Fetched at
# configure time at a pinned tag (never vendored) and linked statically together with the zlib, LZMA
# and zstd it bundles. Defines the target `chdr-static`.

include(FetchContent)
set(BUILD_SHARED_LIBS_SAVED ${BUILD_SHARED_LIBS})
set(BUILD_SHARED_LIBS OFF)
set(INSTALL_STATIC_LIBS OFF CACHE BOOL "" FORCE)
set(WITH_SYSTEM_ZLIB OFF CACHE BOOL "" FORCE)
set(WITH_SYSTEM_ZSTD OFF CACHE BOOL "" FORCE)
FetchContent_Declare(libchdr
    GIT_REPOSITORY https://github.com/rtissera/libchdr.git
    GIT_TAG v0.3.0
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(libchdr)
set(BUILD_SHARED_LIBS ${BUILD_SHARED_LIBS_SAVED})
if(TARGET chdr-benchmark)  # libchdr adds it unconditionally
    set_target_properties(chdr-benchmark PROPERTIES EXCLUDE_FROM_ALL TRUE)
endif()
# Third-party C: its warnings are noise in our /W4 builds.
foreach(t chdr-static zlibstatic lzma zstd)
    if(TARGET ${t})
        get_target_property(_aliased ${t} ALIASED_TARGET)
        if(NOT _aliased)
            target_compile_options(${t} PRIVATE $<IF:$<C_COMPILER_ID:MSVC>,/W0,-w>)
        endif()
    endif()
endforeach()
