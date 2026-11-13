# infamous_join: the friend's JOIN-only client (docs/coop/JOIN_CLIENT.md).
#
# Built from the online co-op's own sources -- the session, the video, the audio, the JOIN window,
# the pairing code, the settings file -- and Dear ImGui. Never from the lift, the PS3 runtime or
# anything that read the disc: it has no game in it and can be given away. A check after every
# link fails the build if a lifted function's symbol (func_XXXXXXXX) or the PPU context shows up
# in the binary (join/check_no_lift.cmake).
#
#   infamous_add_join(PORT_DIR <work/port> IMGUI_DIR <imgui checkout> [BUILD_ID <id>] [BUNDLE_RPATH])
#
# FFmpeg (libavcodec + libavutil: the H.264 decoder) and libopus come from pkg-config; without
# one the client still builds, without picture or sound, and says so. BUNDLE_RPATH: the binary
# looks for its libraries in ./lib beside it first ($ORIGIN, @executable_path), as the package
# from scripts/kit/make_join.sh lays them out.
function(infamous_add_join)
    cmake_parse_arguments(J "BUNDLE_RPATH" "PORT_DIR;IMGUI_DIR;BUILD_ID" "" ${ARGN})
    if(NOT J_IMGUI_DIR OR NOT EXISTS "${J_IMGUI_DIR}/imgui.cpp")
        message(STATUS "infamous_join:   not built (no Dear ImGui at '${J_IMGUI_DIR}')")
        return()
    endif()
    find_package(SDL2 QUIET)
    if(NOT TARGET SDL2::SDL2 AND NOT SDL2_LIBRARIES)
        find_package(PkgConfig QUIET)
        if(PKG_CONFIG_FOUND)
            pkg_check_modules(JOIN_SDL2 QUIET IMPORTED_TARGET sdl2)
        endif()
        if(NOT JOIN_SDL2_FOUND)
            message(STATUS "infamous_join:   not built (no SDL2)")
            return()
        endif()
    endif()
    find_package(Threads REQUIRED)
    find_package(PkgConfig QUIET)
    if(PKG_CONFIG_FOUND)
        pkg_check_modules(JOIN_FFMPEG QUIET IMPORTED_TARGET libavcodec libavutil)
        pkg_check_modules(JOIN_OPUS QUIET IMPORTED_TARGET opus)
    endif()

    set(P "${J_PORT_DIR}")
    set(I "${J_IMGUI_DIR}")
    add_executable(infamous_join
        "${P}/join/join_main.cpp"
        "${P}/coop_join.cpp"
        "${P}/coop_netui.cpp"
        "${P}/coop_session.c"
        "${P}/coop_video.c"
        "${P}/coop_audio.c"
        "${P}/coop_auth.c"
        "${P}/settings.cpp"
        "${I}/imgui.cpp"
        "${I}/imgui_draw.cpp"
        "${I}/imgui_tables.cpp"
        "${I}/imgui_widgets.cpp"
        "${I}/backends/imgui_impl_sdl2.cpp"
        "${I}/backends/imgui_impl_sdlrenderer2.cpp")
    if(NOT J_BUILD_ID)
        set(J_BUILD_ID "dev")
        find_package(Git QUIET)
        if(GIT_FOUND)
            execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --short=10 HEAD
                            WORKING_DIRECTORY "${P}" OUTPUT_VARIABLE _h OUTPUT_STRIP_TRAILING_WHITESPACE
                            RESULT_VARIABLE _rc ERROR_QUIET)
            if(_rc EQUAL 0 AND _h)
                set(J_BUILD_ID "${_h}")
            endif()
        endif()
    endif()
    # INFAMOUS_COOP: ui.h's JOIN declarations; CV_STANDALONE / CA_NO_TAP: no renderer capture and
    # no mix tap (both the host's, and in the toolkit; a source property in the game's tree may
    # put their headers in reach).
    target_compile_definitions(infamous_join PRIVATE
        COOP_JOIN_STANDALONE INFAMOUS_COOP=1 COOP_HAVE_VIDEO=1 COOP_HAVE_AUDIO=1 CV_STANDALONE CA_NO_TAP
        "PORT_BUILD_ID=\"${J_BUILD_ID}\"")
    target_include_directories(infamous_join PRIVATE "${P}" "${I}" "${I}/backends")
    if(TARGET SDL2::SDL2)
        target_link_libraries(infamous_join PRIVATE SDL2::SDL2)
    elseif(TARGET PkgConfig::JOIN_SDL2)
        target_link_libraries(infamous_join PRIVATE PkgConfig::JOIN_SDL2)
    else()
        target_include_directories(infamous_join PRIVATE ${SDL2_INCLUDE_DIRS})
        target_link_libraries(infamous_join PRIVATE ${SDL2_LIBRARIES})
    endif()
    target_link_libraries(infamous_join PRIVATE Threads::Threads)
    if(JOIN_FFMPEG_FOUND)
        target_compile_definitions(infamous_join PRIVATE COOP_HAVE_FFMPEG=1)
        target_link_libraries(infamous_join PRIVATE PkgConfig::JOIN_FFMPEG)
        set(_v "FFmpeg ${JOIN_FFMPEG_libavcodec_VERSION}")
    else()
        set(_v "no FFmpeg: no picture")
    endif()
    if(JOIN_OPUS_FOUND)
        target_compile_definitions(infamous_join PRIVATE COOP_HAVE_OPUS=1)
        target_link_libraries(infamous_join PRIVATE PkgConfig::JOIN_OPUS)
        string(APPEND _v ", Opus ${JOIN_OPUS_VERSION}")
    else()
        string(APPEND _v ", no Opus: no sound")
    endif()
    if(WIN32)
        target_link_libraries(infamous_join PRIVATE ws2_32)
        if(MINGW)
            # libgcc, libstdc++, winpthread inside; SDL2, FFmpeg and Opus stay DLLs (LGPL: relinkable)
            target_link_options(infamous_join PRIVATE -static-libgcc -static-libstdc++ -Wl,-Bstatic -lwinpthread -Wl,-Bdynamic)
            set_target_properties(infamous_join PROPERTIES WIN32_EXECUTABLE OFF)
        endif()
    else()
        target_link_libraries(infamous_join PRIVATE m)
    endif()
    if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        set_source_files_properties("${P}/coop_session.c" "${P}/coop_video.c" "${P}/coop_audio.c" "${P}/coop_auth.c"
            "${P}/coop_join.cpp" "${P}/coop_netui.cpp" "${P}/join/join_main.cpp"
            PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Wno-unused-parameter")
    endif()
    if(J_BUNDLE_RPATH)
        if(APPLE)
            set_target_properties(infamous_join PROPERTIES BUILD_RPATH "@executable_path/lib" INSTALL_RPATH "@executable_path/lib")
        elseif(UNIX)
            set_target_properties(infamous_join PROPERTIES BUILD_RPATH "\$ORIGIN/lib" INSTALL_RPATH "\$ORIGIN/lib")
        endif()
    endif()
    # no lifted code, ever: checked on the linked binary
    add_custom_command(TARGET infamous_join POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -DBIN=$<TARGET_FILE:infamous_join> "-DNM=${CMAKE_NM}"
                -P "${P}/join/check_no_lift.cmake"
        VERBATIM)
    message(STATUS "infamous_join:   JOIN-only client (${_v}), build ${J_BUILD_ID}")
endfunction()
