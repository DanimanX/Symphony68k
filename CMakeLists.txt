cmake_minimum_required(VERSION 3.20)
project(BubbleSymphony VERSION 0.0.1 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(BS_NATIVE "Recompiled game code: link the C routines from Taitof3Decomp (OFF = interpreter-only fallback build)" ON)
if(BS_NATIVE)
  include(cmake/native.cmake)   # defines target bsnative (decompiled routines + generated table)
endif()
option(BS_SDL2 "Build the host against the system SDL2 (handhelds whose firmware SDL2 drives the GPU; SDL3 has no driver there)" OFF)
if(BS_SDL2)
  find_package(SDL2 REQUIRED)
  set(BS_SDL_TARGET SDL2::SDL2)
else()
  option(BS_FETCH_SDL "Download and build SDL3 if no system SDL3 is found" ON)
  find_package(SDL3 CONFIG QUIET)
  if(NOT SDL3_FOUND)
    if(NOT BS_FETCH_SDL)
      message(FATAL_ERROR "SDL3 not found (install it or configure with -DBS_FETCH_SDL=ON)")
    endif()
    include(FetchContent)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(SDL3 URL https://github.com/libsdl-org/SDL/releases/download/release-3.4.0/SDL3-3.4.0.tar.gz)
    FetchContent_MakeAvailable(SDL3)
  endif()

  set(BS_SDL_TARGET SDL3::SDL3)
endif()

# Musashi 68EC020 core (MIT), pre-generated ops in third_party/musashi
add_library(musashi STATIC
  third_party/musashi/m68kcpu.c
  third_party/musashi/m68kops.c
  third_party/musashi/m68kdasm.c
  third_party/musashi/softfloat/softfloat.c)
target_include_directories(musashi PUBLIC third_party/musashi)
target_compile_options(musashi PRIVATE -w)
target_link_libraries(musashi PUBLIC m)
target_compile_definitions(musashi PUBLIC M68K_EMULATE_INT_ACK=1)

add_library(miniz STATIC third_party/miniz/miniz.c)
target_include_directories(miniz PUBLIC third_party/miniz)
target_compile_options(miniz PRIVATE -w)

add_library(f3video STATIC src/video/f3_video.c src/video/hd_upscale.c)
find_package(Threads REQUIRED)
target_link_libraries(f3video PUBLIC Threads::Threads)
target_include_directories(f3video PUBLIC src/video)
target_compile_options(f3video PRIVATE -Wall -Wextra)

add_executable(bubblesymphony
  src/host/main.cpp
  src/host/audio_remaster.cpp
  src/host/bezel.cpp
  src/host/menu.cpp)
target_link_libraries(bubblesymphony PRIVATE ${BS_SDL_TARGET} f3machine f3video)
option(BS_STATIC_CXX "Link libstdc++/libgcc statically (handheld builds made on an old glibc)" OFF)
if(BS_STATIC_CXX)
  target_link_options(bubblesymphony PRIVATE -static-libstdc++ -static-libgcc)
endif()
if(MINGW)
  # Ship one self-contained .exe: without this it needs libstdc++-6.dll, libgcc_s_seh-1.dll and libwinpthread-1.dll from
  # MSYS2, which a normal Windows (or Wine/Proton) install does not have (loader error c0000135).
  target_link_options(bubblesymphony PRIVATE -static -static-libgcc -static-libstdc++)
endif()
if(BS_SDL2)
  target_compile_definitions(bubblesymphony PRIVATE BS_SDL2=1)
  target_link_libraries(bubblesymphony PRIVATE ${CMAKE_DL_LIBS})
endif()
target_compile_options(bubblesymphony PRIVATE -Wall -Wextra)
target_compile_definitions(bubblesymphony PRIVATE BS_VERSION="${PROJECT_VERSION}")

add_library(romset STATIC src/host/romset.c)
target_include_directories(romset PUBLIC src/host)
target_link_libraries(romset PUBLIC miniz)
target_compile_options(romset PRIVATE -Wall -Wextra)

file(GLOB BS_SOUND_SRC src/sound/*.c)
add_library(f3sound STATIC ${BS_SOUND_SRC})
target_include_directories(f3sound PUBLIC src/sound)
target_link_libraries(f3sound PUBLIC musashi)
target_compile_options(f3sound PRIVATE -Wall -Wextra)

add_library(f3machine STATIC src/machine/f3.c src/machine/eeprom93c46.c)
target_include_directories(f3machine PUBLIC src/machine)
target_link_libraries(f3machine PUBLIC f3sound musashi romset)
if(BS_NATIVE)
  set(_bs_prof_c "${CMAKE_BINARY_DIR}/generated/bs_native_profile.c")
  execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/embed_profile.py"
                          "${CMAKE_SOURCE_DIR}/src/native/native_profile.tsv" "${_bs_prof_c}" COMMAND_ERROR_IS_FATAL ANY)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/native/native_profile.tsv")
  target_sources(f3machine PRIVATE src/machine/f3_native.c src/native/f3mem_shim.c "${_bs_prof_c}")
  target_compile_definitions(f3machine PUBLIC BS_NATIVE=1)
  target_compile_definitions(musashi PUBLIC M68K_INSTRUCTION_HOOK=1)
  target_include_directories(f3machine PRIVATE src/native)
  target_link_libraries(f3machine PUBLIC bsnative)
endif()
target_compile_options(f3machine PRIVATE -Wall -Wextra)

add_executable(romcheck tools/romcheck.c)
target_link_libraries(romcheck PRIVATE romset)

add_executable(f3run tools/f3run.c)
target_link_libraries(f3run PRIVATE f3machine)

enable_testing()
add_executable(test_eeprom tests/test_eeprom.c)
target_link_libraries(test_eeprom PRIVATE f3machine)
add_test(NAME eeprom COMMAND test_eeprom)
set_tests_properties(eeprom PROPERTIES PASS_REGULAR_EXPRESSION "eeprom ok")

add_executable(test_video tests/test_video.c)
target_link_libraries(test_video PRIVATE f3video)
add_test(NAME video_extend COMMAND test_video)
set_tests_properties(video_extend PROPERTIES PASS_REGULAR_EXPRESSION "video ok")
add_test(NAME no_rom_message COMMAND bubblesymphony)
set_tests_properties(no_rom_message PROPERTIES PASS_REGULAR_EXPRESSION "ROM not found" WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
