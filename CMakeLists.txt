cmake_minimum_required(VERSION 3.20)
project(wbml_recomp CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
add_compile_options(-Wall -Wextra)

find_package(OpenSSL REQUIRED)
find_package(ZLIB REQUIRED)

# --- runtime library (no game-derived content) ---
add_library(wbml_runtime STATIC
  src/runtime/mc8123.cpp
  src/runtime/system1.cpp
  src/runtime/video.cpp
  src/runtime/sn76489.cpp
  src/runtime/sound.cpp
  src/z80/z80dasm.cpp
  src/z80/z80_flags.cpp
  src/z80/z80_core.cpp
  src/z80/z80_interp.cpp
)
target_include_directories(wbml_runtime PUBLIC src)
target_link_libraries(wbml_runtime PUBLIC OpenSSL::SSL OpenSSL::Crypto ZLIB::ZLIB)

# --- tools ---
add_executable(romimport tools/romimport/romimport.cpp)
target_link_libraries(romimport PRIVATE wbml_runtime)

enable_testing()
add_subdirectory(tests)
add_executable(z80dis tools/z80dis/z80dis.cpp)
target_link_libraries(z80dis PRIVATE wbml_runtime)
add_executable(m1run tools/m1run/m1run.cpp)
target_link_libraries(m1run PRIVATE wbml_runtime)
add_executable(vramdump tools/vramdump/vramdump.cpp)
target_link_libraries(vramdump PRIVATE wbml_runtime)
add_executable(soundrun tools/soundrun/soundrun.cpp)
target_link_libraries(soundrun PRIVATE wbml_runtime)

# PSG audio generator: co-scheduled sound CPU + 2x SN76489A -> 48 kHz mono WAV.
add_executable(psgaudio tools/psgaudio/psgaudio.cpp)
target_link_libraries(psgaudio PRIVATE wbml_runtime)
# --- Z80 static recompiler front end (M-recomp slice 1) ---
# z80_decode is the structured decoder shared by the disassembler and the recompiler
# (PROMPT-recompd §3); z80recomp does recursive-descent + CFG over a Z80 image.
add_library(z80_decode STATIC tools/z80recomp/z80_decode.cpp)
target_include_directories(z80_decode PUBLIC tools/z80recomp)
add_executable(z80recomp tools/z80recomp/z80recomp.cpp)
target_link_libraries(z80recomp PRIVATE z80_decode)
# z80_flags unit test is defined in tests/CMakeLists.txt

# --- Optional SDL3 host layer + app (the shipped build; PROMPT D2) ---
# Guarded so the default build (and ROM-less CI) is unaffected: with the option
# OFF nothing SDL-related is fetched or built. When ON, SDL3 is fetched + built
# via FetchContent at a pinned release (D2: "vendor/build SDL3 when reached")
# and the host layer + app are compiled. Headless validation uses SDL's dummy
# video driver (SDL_VIDEO_DRIVER=dummy).
option(WBML_BUILD_HOST "Build the SDL3 host layer + app (fetches/builds SDL3)" OFF)
if(WBML_BUILD_HOST)
    include(FetchContent)
    FetchContent_Declare(SDL3
        GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
        GIT_TAG        release-3.4.22
        GIT_SHALLOW    TRUE)
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON  CACHE BOOL "" FORCE)
    set(SDL_TESTS  OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(SDL3)
    add_subdirectory(src/host)
endif()
