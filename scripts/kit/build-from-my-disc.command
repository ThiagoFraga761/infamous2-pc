#!/usr/bin/env bash
# inFAMOUS 2 -- build the game from YOUR OWN disc dump (macOS). Double-click in
# Finder; it asks for the folder of your dump (the one with PS3_GAME). From a
# terminal the options of build-from-my-disc.sh work too:
#   ./build-from-my-disc.command --coop /path/to/BCUS98125
cd "$(dirname "$0")" || exit 1

if ! xcode-select -p >/dev/null 2>&1; then
    echo "The Xcode command line tools are missing; a window to install them opens now."
    echo "Run this again when they are installed."
    xcode-select --install
    exit 1
fi
if ! command -v brew >/dev/null; then
    for b in /opt/homebrew/bin/brew /usr/local/bin/brew; do [ -x "$b" ] && eval "$("$b" shellenv)" && break; done
fi
if command -v brew >/dev/null; then
    need=()
    for f in cmake ninja sdl2 glslang spirv-cross python libpng; do brew list --formula "$f" >/dev/null 2>&1 || need+=("$f"); done
    if [ ${#need[@]} -gt 0 ]; then
        read -r -p "Homebrew packages missing: ${need[*]}. Install them now? [y/N] " ans
        case "$ans" in [yYsS]*) brew install "${need[@]}" ;; esac
    fi
else
    echo "Homebrew (https://brew.sh) is not installed: the check below says what is missing."
fi

has_dir=0
for a in "$@"; do case "$a" in -*) ;; *) has_dir=1 ;; esac; done
if [ "$has_dir" = 0 ]; then
    dir=$(osascript -e 'POSIX path of (choose folder with prompt "inFAMOUS 2: the folder of your disc dump (the one with PS3_GAME)")' 2>/dev/null) ||
        { echo "no folder chosen"; exit 1; }
    set -- "$@" "$dir"
fi
./build-from-my-disc.sh "$@"
status=$?
echo
read -r -p "Press Enter to close. " _
exit $status
