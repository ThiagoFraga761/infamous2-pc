# Cross-compiling the port for Windows from Fedora (mingw64-* packages).
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER x86_64-w64-mingw32-gcc)
set(CMAKE_CXX_COMPILER x86_64-w64-mingw32-g++)
set(CMAKE_RC_COMPILER x86_64-w64-mingw32-windres)
# MINGW_EXTRA_PREFIXES (env, ';'-separated): further sysroots searched first, e.g.
# the SDL2 MinGW development release and the glslang build that
# scripts/build-windows.sh puts in work/build-deps (Fedora has no mingw64-SDL2).
set(CMAKE_FIND_ROOT_PATH $ENV{MINGW_EXTRA_PREFIXES} /usr/x86_64-w64-mingw32/sys-root/mingw)
set(CMAKE_PREFIX_PATH $ENV{MINGW_EXTRA_PREFIXES})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
# pkg-config must look in the MinGW sysroot, not at the host's ffmpeg/opus
# (their .so files cannot link into an .exe). Without MinGW builds of them the
# online co-op video/audio is simply left out; local split screen is unaffected.
if(EXISTS /usr/bin/x86_64-w64-mingw32-pkg-config)
    set(PKG_CONFIG_EXECUTABLE /usr/bin/x86_64-w64-mingw32-pkg-config CACHE FILEPATH "" FORCE)
endif()
