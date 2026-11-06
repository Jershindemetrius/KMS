cmake_minimum_required(VERSION 3.20)

project(focus_spike
    VERSION 2.0.0
    DESCRIPTION "Focus View Spike: Windows-only H.264 encode/decode benchmark via Media Foundation (no FFmpeg, no vcpkg)"
    LANGUAGES CXX
)

# Windows-only: Media Foundation MFTs ship with the Windows SDK; no extra dependencies.
if(NOT MSVC)
    message(FATAL_ERROR "focus_spike requires MSVC (Windows-only).")
endif()
if(NOT WIN32)
    message(FATAL_ERROR "focus_spike is Windows-only.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(POLICY CMP0141)
    cmake_policy(SET CMP0141 NEW)
endif()

add_executable(focus_spike main.cpp)

target_link_libraries(focus_spike PRIVATE
    mfplat.lib
    mfreadwrite.lib
    mfuuid.lib
    mf.lib
    d3d11.lib
    dxgi.lib
    ole32.lib
    uuid.lib
)

target_compile_options(focus_spike PRIVATE /W4 /permissive- /utf-8 /EHsc)

set_target_properties(focus_spike PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)
