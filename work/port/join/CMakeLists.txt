# infamous_join on its own: the friend's client for online co-op, with no game in it.
#
#   cmake -S work/port/join -B build-join -G Ninja -DCMAKE_BUILD_TYPE=Release \
#         -DIMGUI_DIR=<imgui checkout>          (or -DPS3RECOMP_DIR=<patched toolkit>)
#   cmake --build build-join && ctest --test-dir build-join
#
# Needs SDL2; FFmpeg (libavcodec, libavutil) and libopus through pkg-config for picture and
# sound. scripts/kit/make_join.sh packs the result with the libraries it needs. The game's own
# build (work/port, -DINFAMOUS_COOP=ON) and work/port/liftless add the same target.
cmake_minimum_required(VERSION 3.20)
project(InfamousJoin LANGUAGES C CXX)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

get_filename_component(PORT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(IMGUI_DIR "" CACHE PATH "Dear ImGui (v1.91.x) checkout")
if(NOT IMGUI_DIR AND DEFINED PS3RECOMP_DIR)
    set(IMGUI_DIR "${PS3RECOMP_DIR}/libs/thirdparty/imgui")
endif()
if(NOT IMGUI_DIR OR NOT EXISTS "${IMGUI_DIR}/imgui.cpp")
    message(FATAL_ERROR "-DIMGUI_DIR=<Dear ImGui checkout> (or -DPS3RECOMP_DIR=<toolkit with libs/thirdparty/imgui>)")
endif()
option(JOIN_BUNDLE_RPATH "Look for the libraries in ./lib beside the binary (the package's layout)" ON)
set(JOIN_BUILD_ID "" CACHE STRING "Build id shown to the host (default: the commit)")

include("${CMAKE_CURRENT_SOURCE_DIR}/join.cmake")
if(JOIN_BUNDLE_RPATH)
    infamous_add_join(PORT_DIR "${PORT_DIR}" IMGUI_DIR "${IMGUI_DIR}" BUILD_ID "${JOIN_BUILD_ID}" BUNDLE_RPATH)
else()
    infamous_add_join(PORT_DIR "${PORT_DIR}" IMGUI_DIR "${IMGUI_DIR}" BUILD_ID "${JOIN_BUILD_ID}")
endif()
if(NOT TARGET infamous_join)
    message(FATAL_ERROR "infamous_join could not be configured (see above)")
endif()

enable_testing()
add_test(NAME join_no_lift COMMAND "${CMAKE_COMMAND}" -DBIN=$<TARGET_FILE:infamous_join> "-DNM=${CMAKE_NM}"
         -P "${CMAKE_CURRENT_SOURCE_DIR}/check_no_lift.cmake")
add_test(NAME join_version COMMAND infamous_join --version)
install(TARGETS infamous_join RUNTIME DESTINATION .)
