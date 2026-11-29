# Skip cutscenes — request and findings (2026-11-26)

## Request

Thiago is tired of rewatching cutscenes while testing. A built-in mod, on by
default, switchable in the Mods tab and `[mods]` of `user/settings.ini`, that
lets the player skip:

- the pre-rendered Bink videos (boot logos `movies/cutscene/splash_*.bik`, the
  comic-style story videos `v_*.bik`);
- the real-time cutscenes drawn by the engine (e.g. the pier after a new game).

Skipping must leave the game where watching to the end would: no soft-lock,
scripts and flags advanced. The game's own skip path is preferred. Linux and
Windows builds both get it.

## How the game plays and ends things (BCUS98125 01.00)

Found with `work/tools/re/who.py`, then checked in the running game with
`PS3RECOMP_RE_WATCH` plus a scratch `/proc/<pid>/mem` poke (not committed).

### Bink videos: `CMovie` and the "SP Movie Player" thread

- `CMovie` (class 545) has the script member `ALLOW_ABORT` at +0x35; its
  constructor (0x1D3610) sets it to 1.
- The player loop is `func_001D1B58` (thread "SP Movie Player", 0x1D00F0). At
  entry it computes "may abort" = `ALLOW_ABORT && func_001246C8()` and keeps
  it on its stack. Every frame it then checks the byte **`0xA08799`**: when it
  is set, "may abort" holds and 2800 ticks of the game clock (`0x9BFC94`)
  have passed since the first frame, it leaves through the same exit as the
  end of the file (0x1D226C, plus a stop of the sound), so the script sees the
  movie finish normally.
- Byte **`0xA0879A`** is 1 while a movie plays and 0 otherwise.
- `func_001246C8` (also the getter of a script global, via 0x4D8FC) answers
  yes when the install state `0x9F7594` is 3 and the byte **`0xA008A3`** is set
  (or a few install/system states, not reached here).
- In the game nothing set `0xA08799` on ✕, START or ○ during
  `v_00_intro_montage_g.bik` (110 s, plays after "new game"): the videos have
  no skip button of their own. START during a video does nothing (△ toggles
  subtitles).
- Measured: with `0xA008A3 = 1` set before the video opens, writing
  `0xA08799 = 1` eight seconds in ended the video within 50 ms
  (`0xA0879A` back to 0) and the pier cutscene started as after a full watch.
  The game does not clear `0xA08799` itself; left at 1, the next video would
  end too, so the writer must clear it when the video is over.

### Real-time cutscenes: the game's own "Pular vídeo"

- The pause menu during the pier cutscene of a new game shows OPÇÕES,
  CONTROLES, DADOS SALVOS. The language files carry `u_menu_skip_cutscene`
  ("Skip Cutscene" / "Pular vídeo").
- The same byte **`0xA008A3`** is a script global (setter 0x4AB64 through
  0x4BA1D4): with it at 1 the pause menu of the same cutscene shows **PULAR
  VÍDEO** between CONTROLES and DADOS SALVOS. It is 0 through the prologue of
  a new game and 1 once a later save is loaded (the "23. Energizando
  Floodtown" test save sets it on load): it is the game's "cutscenes may be
  skipped" switch, off only for a first run of the prologue.
- So the safest in-engine skip is the game's own menu entry, made available
  everywhere by keeping `0xA008A3` at 1.
- `0xA008A3` lies in the player block at `0x9F7620` that the game saves. A
  save made while the mod forces it may keep it; that is the state every save
  after the prologue already has.

### Boot logos

`splash_america.bik` (and the other regions) is opened through `cellFsOpen`;
when it is missing the game goes on without it. The toolkit already answers
ENOENT for paths listed in `PS3RECOMP_TEST_SKIP_MOVIES` (`runtime/ppu/ppu_fs.cpp`),
which the test harness uses (`docs/TESTING.md`): no toolkit change needed.

## Design

Mod `skipcut` in `work/port/mods/skipcut/` (CMake `INFAMOUS_MOD_SKIPCUT`, on):

| Option (`[mod.skipcut]`) | Default | What |
|---|---|---|
| `[mods] skipcut` | 1 | the switch |
| `pause_entry` | 1 | keep `0xA008A3` at 1: the game's "Pular vídeo" in the pause menu |
| `hold_videos` | 1 | hold START (pad Start/Options, keyboard Enter) to end a Bink video |
| `hold_ms` | 1000 | how long (300-3000) |
| `boot_logos` | 1 | hide `splash_*` so the boot logo video is not played |

- A worker thread (std::thread, Linux and Windows) polls every 10 ms once
  guest memory is up: keeps `0xA008A3` set; while `0xA0879A` is 1 it times a
  fresh START hold (`cellPad_host_peek`, so pad and keyboard, nothing while
  the F1 menu has the input) and on completion writes `0xA08799 = 1`; when the
  video is over (or 5 s later) it writes 0 back.
- The hint "Segure START para pular" with a progress bar is drawn by the UI's
  draw callback while a video plays (`skipcut_mod_draw`), and turns the UI
  pass on only for that time.
- The boot logo: `PS3RECOMP_TEST_SKIP_MOVIES=splash_` through the settings
  export (never over a value already in the environment).
- Hooks in the base: one call in `settings.cpp` (export), the card and the
  draw call in `ui.cpp`, the CMake option. No toolkit change.

## Not done

- A hold-to-skip for the real-time cutscenes: the game's skip is a menu
  entry (START opens the pause menu on press), so the mod makes the entry
  available rather than driving the menu.
- Windows: the code is portable (std::thread, no POSIX calls) but was not
  built or run on Windows in this session.
