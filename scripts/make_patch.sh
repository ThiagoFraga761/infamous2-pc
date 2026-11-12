#!/usr/bin/env bash
# Regenerate work/patches/ps3recomp.patch from a ps3recomp checkout: every
# change against the upstream base commit, minus build trees, firmware the
# toolkit can lift locally (fw_spu/), save data, local tool configuration,
# scratch/ (the conformance driver tools/test_ppu_lift.py regenerates on every
# run, the lift-audit baseline; ignored in the fork, so never committed), and
# Dear ImGui (scripts/setup.sh clones it at a fixed tag).
#
#   scripts/make_patch.sh [toolkit dir]          the toolkit's committed HEAD
#   scripts/make_patch.sh --worktree [dir]       its working tree, uncommitted edits included
#   scripts/make_patch.sh --check [dir]          exit 1 if the patch is not what HEAD gives
#
# (default dir: $PS3RECOMP_DIR, else ./ps3recomp)
#
# HEAD by default: a fork being edited by several people at once has
# half-done work in its tree, and the patch CI builds is what was committed.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
UPSTREAM=https://github.com/sp00nznet/ps3recomp.git
BASE=42f5f8f9415117f324ca438c46573f2caca63468
OUT="$ROOT/work/patches/ps3recomp.patch"
mode=head
case "${1:-}" in
    --worktree) mode=worktree; shift ;;
    --check)    mode=check; shift ;;
esac
SRC="${1:-${PS3RECOMP_DIR:-$ROOT/ps3recomp}}"
[ -d "$SRC/tools" ] || { echo "no toolkit at $SRC" >&2; exit 1; }
tmp=$(mktemp -d)
trap 'rm -rf "${tmp:?}"' EXIT

if [ "$mode" = worktree ]; then
    tree="$SRC"
else
    git -C "$SRC" rev-parse --verify -q HEAD >/dev/null || { echo "$SRC is not a git checkout (use --worktree)" >&2; exit 1; }
    if ! git -C "$SRC" diff --quiet HEAD --; then
        echo "note: $SRC has uncommitted changes; they are NOT in the patch:" >&2
        git -C "$SRC" diff --stat HEAD -- | sed 's/^/  /' >&2
    fi
    tree="$tmp/head"
    mkdir -p "$tree"
    git -C "$SRC" archive --format=tar HEAD | tar -x -C "$tree"
    echo "toolkit: $SRC at $(git -C "$SRC" rev-parse --short HEAD)" >&2
fi

git clone -q --no-checkout "$UPSTREAM" "$tmp/up"
git -C "$tmp/up" checkout -q "$BASE"
rsync -a --delete --exclude .git --exclude fw_spu --exclude gamedata --exclude build \
    --exclude 'build-*' --exclude __pycache__ --exclude .ruff_cache --exclude '.mcp.json' \
    --exclude 'mcp.json' --exclude '.env' --exclude '.env.*' \
    --exclude '/scratch' --exclude '/libs/thirdparty/imgui' "$tree/" "$tmp/up/"
git -C "$tmp/up" add -A
if [ "$mode" = check ]; then
    git -C "$tmp/up" diff --cached > "$tmp/new.patch"
    if cmp -s "$tmp/new.patch" "$OUT"; then
        echo "patch is current"
    else
        echo "work/patches/ps3recomp.patch is not what $SRC's HEAD gives -- run scripts/make_patch.sh" >&2
        exit 1
    fi
else
    git -C "$tmp/up" diff --cached > "$OUT"
    git -C "$tmp/up" diff --cached --stat | tail -1
fi
