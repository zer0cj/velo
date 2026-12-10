cmake_minimum_required(VERSION 3.21)

# The single source of Velo's version: the exes' version resources and the
# installer all read it from here.
project(Velo VERSION 0.3.1 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Static CRT: fewer DLLs to load at startup.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

configure_file(src/viewer/version.h.in ${CMAKE_CURRENT_BINARY_DIR}/generated/version.h @ONLY)

set(VELO_DEFINES UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
set(VELO_OPTIONS $<$<COMPILE_LANGUAGE:CXX>:/W4 /permissive- /utf-8 /MP /EHsc>)

# Shared by both processes: decoding, folders, file operations, settings,
# export, file associations, and the glass UI surface.
add_library(VeloCore STATIC
    src/core/animation.cpp
    src/core/decoder.cpp
    src/core/nativeformats.cpp
    src/core/folder.cpp
    src/core/fileops.cpp
    src/core/settings.cpp
    src/core/exporter.cpp
    src/core/assoc.cpp
    src/core/glass.cpp
)
target_include_directories(VeloCore PUBLIC src/core)
target_compile_definitions(VeloCore PUBLIC ${VELO_DEFINES})
target_compile_options(VeloCore PRIVATE ${VELO_OPTIONS})
target_link_libraries(VeloCore PUBLIC
    mscms d3d11 dxgi d2d1 dwrite dxguid windowscodecs dwmapi shlwapi shell32 ole32 oleaut32 propsys uuid)

# Velo.exe: the lightweight Quick View process.
add_executable(Velo WIN32
    src/viewer/main.cpp
    src/viewer/viewer.cpp
    src/viewer/velo.rc
    src/viewer/velo.manifest
)
target_include_directories(Velo PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_compile_options(Velo PRIVATE ${VELO_OPTIONS})
target_link_libraries(Velo PRIVATE VeloCore comctl32 delayimp)
# Only dialogs and exports use these, so they load when first needed rather than at startup.
target_link_options(Velo PRIVATE /DELAYLOAD:comctl32.dll /DELAYLOAD:oleaut32.dll)

# VeloEdit.exe: Edit mode, started from Quick View when the user asks for it.
add_executable(VeloEdit WIN32
    src/editor/main.cpp
    src/editor/editor.cpp
    src/editor/editor.rc
    src/viewer/velo.manifest
)
target_include_directories(VeloEdit PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_compile_options(VeloEdit PRIVATE ${VELO_OPTIONS})
target_link_libraries(VeloEdit PRIVATE VeloCore)
