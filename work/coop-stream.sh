#!/usr/bin/env bash
# inFAMOUS 2 co-op, ONE world: the game runs here, the second player is a second controller on
# port 1. Start Sunshine on this PC and connect Moonlight from the ROG (or plug a second pad):
# the controller Moonlight forwards shows up as the second pad. PS3RECOMP_COOP_LEASH (cm, default
# 1500) is how far the second Cole may stray from the first before being put back beside him.
export PS3RECOMP_COOP_MODE=stream
export PS3RECOMP_PAD_FIRST_PORT=1   # the first controller is player 2; the keyboard and mouse stay player 1
export SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS=1   # the host window is not always focused (Sunshine, a terminal on top)
exec "$(dirname "$0")/play.sh" "$@"
