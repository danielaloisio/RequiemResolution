cmake_minimum_required(VERSION 3.20)
project(RequiemResolution LANGUAGES CXX)

if(NOT WIN32)
    message(FATAL_ERROR "Target must be Windows.")
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "Requiem is a 32-bit game: configure with '-A Win32'.")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()
# Static runtime: players do not need to install the Visual C++ Redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
if(MSVC)
    add_compile_options(/W4 /utf-8)
else()
    # The game (old MSVC) only aligns the stack to 4 bytes; GCC assumes 16.
    add_compile_options(-Wall -Wextra -mstackrealign)
endif()

# d3d9.dll: proxy, loaded by the game's own ddraw.dll and glide2x.dll.
add_library(d3d9 SHARED src/proxy.cpp src/video.cpp src/dllmain.cpp src/d3d9.def)
target_link_libraries(d3d9 PRIVATE user32 gdi32)
set_target_properties(d3d9 PROPERTIES PREFIX "")
if(MINGW)
    target_link_options(d3d9 PRIVATE -static -s -Wl,--enable-stdcall-fixup)
endif()

# Test program: run it next to d3d9.dll. Links to the proxy, so both must be in the same folder.
add_executable(host tests/host.cpp)
target_link_libraries(host PRIVATE d3d9 user32 gdi32)
if(MINGW)
    target_link_options(host PRIVATE -static)
endif()
