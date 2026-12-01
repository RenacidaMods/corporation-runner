cmake_minimum_required(VERSION 3.25)
project(CorporationRunner C CXX)

# The machine (processor, PC hardware, DOS and BIOS stand-ins), shared by the test driver and the window.
# ymfm (Aaron Giles, BSD 3-clause): the AdLib card's sound chip
add_library(ymfm STATIC src/third_party/ymfm/ymfm_opl.cpp src/third_party/ymfm/ymfm_adpcm.cpp src/third_party/ymfm/ymfm_pcm.cpp)
target_include_directories(ymfm PUBLIC src/third_party/ymfm)
target_compile_features(ymfm PUBLIC cxx_std_14)
if(MSVC)
  target_compile_options(ymfm PRIVATE /W1 /utf-8)
endif()

add_library(machine STATIC src/cpu.c src/machine.c src/ega.c src/dos.c src/bios.c src/sound.c src/hitcue.c src/controls.c src/journal.c src/profile.c src/view.c src/opl.cpp)
target_link_libraries(machine PUBLIC ymfm)
target_include_directories(machine PUBLIC src)
target_compile_definitions(machine PUBLIC _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_WARNINGS)
if(MSVC)
  target_compile_options(machine PUBLIC /W3 /utf-8 /wd4244 /wd4267)
endif()

# corprun: the test driver (no window; timed keys in, pictures out)
add_executable(corprun src/main.c)
target_link_libraries(corprun PRIVATE machine)

# corporation: the playable program (SDL3 window). SDL3 is the copy already built on this PC for the
# Zone Raiders port, kept in vcpkg_installed (not in git).
set(SDL3_LOCAL ${CMAKE_SOURCE_DIR}/vcpkg_installed/x86-windows)
add_executable(corporation WIN32 src/window.c)
target_include_directories(corporation PRIVATE ${SDL3_LOCAL}/include)
target_link_libraries(corporation PRIVATE machine ${SDL3_LOCAL}/lib/SDL3.lib)
add_custom_command(TARGET corporation POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${SDL3_LOCAL}/bin/SDL3.dll $<TARGET_FILE_DIR:corporation>)
