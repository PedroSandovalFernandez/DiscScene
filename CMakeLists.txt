cmake_minimum_required(VERSION 3.24)
project(DiscScene LANGUAGES CXX RC)

# Independent copy of the plugin code (forked 2026-11-18); the AIMP plugin is left untouched.
set(ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(DiscScene WIN32
    src/main.cpp
    src/SystemTrackInfoReader.cpp
    src/Overlay2D.cpp
    ${ROOT}/src/Visualization.cpp
    ${ROOT}/src/Renderer.cpp
    ${ROOT}/src/D3D11PrototypeRenderer.cpp
    ${ROOT}/src/ArtworkResolver.cpp
    ${ROOT}/src/BackColorCorrection.cpp
    ${ROOT}/src/TrayFallbackColor.cpp
    ${ROOT}/src/Config.cpp
    ${ROOT}/src/UiText.cpp
    ${ROOT}/src/SettingsDialog.cpp
    ${ROOT}/src/ArtworkDialog.cpp
    ${ROOT}/src/OnlineArtworkDownloader.cpp
    ${ROOT}/src/HttpClient.cpp
    ${ROOT}/src/Logger.cpp
    ${ROOT}/resources/MiauD3DAssets.rc
)
target_include_directories(DiscScene PRIVATE "${ROOT}/src")
target_include_directories(DiscScene SYSTEM PRIVATE "${ROOT}/sdk")
target_compile_definitions(DiscScene PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(DiscScene PRIVATE
    gdiplus ole32 user32 gdi32 msimg32 winhttp shell32 comctl32 comdlg32
    d3d11 dxgi d3dcompiler windowscodecs dwmapi windowsapp)
if(MSVC)
    target_compile_options(DiscScene PRIVATE /W3 /permissive- /EHsc /utf-8 /wd4828 /MP)
    set_property(TARGET DiscScene PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
endif()
set_target_properties(DiscScene PROPERTIES
    OUTPUT_NAME "DiscScene"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
