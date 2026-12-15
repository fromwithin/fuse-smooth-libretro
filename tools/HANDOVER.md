# Fuse Smooth: handover notes

Notes for picking up work on Fuse Smooth in a new session. Written
13 December 2026, after the first release.

## Working rules

- **Ask Mike before any full recompile or release rebuild.** He may have more
  changes to add first.
- **No backward compatibility for settings that were never publicly
  released.** Before 1.10.1-smooth.1 there was no public release, so removed
  settings were simply dropped. From now on, settings in a release do need
  handling if they change.
- **Downloaded code is read, not run.** In Claude sessions, other people's
  repositories (upstream fuse-libretro, bionic, LLVM) are only read and
  compiled, never run through their own Makefiles, generators or scripts.
  The core is built with `tools/build.py`, which reads the source list from
  `build/Makefile.common` as text. Running Fuse's and libspectrum's own perl
  generators from Mike's repo or official release tarballs is fine.
- Mike patches his repos from `git format-patch` files (`git am`), and pushes
  himself.

## The project

Fuse Smooth is Fuse (the ZX Spectrum emulator) with **game speed**: games are
held to a steady target frame rate, so they don't slow down when a lot is
happening on screen. It's Mike's (GitHub: fromwithin) port of his game speed
patch.

| | Desktop emulator | RetroArch core |
|---|---|---|
| Repository | github.com/fromwithin/fuse-smooth | github.com/fromwithin/fuse-smooth-libretro |
| Branch | `force-frame-rate` (default) | `force-frame-rate` (default) |
| Based on | Fuse 1.10.1 | libretro/fuse-libretro, updated to Fuse 1.10.1 |
| Release | v1.10.1-smooth.1, tag at 0e278a12 | v1.10.1-smooth.1, tag at 03a2446 |
| Licence | GPL 2 or later | GPL 3 |
| Downloads | Linux x86-64 (GTK, SDL), Windows x64 (Win32 UI, SDL), source tarball, libspectrum 1.8.0 source | Linux x86-64, Windows x64, Android arm64-v8a and armeabi-v7a |

Both were released on GitHub on 7 December 2026 and announced on Facebook and
Reddit. Other places suggested for announcements: the Spectrum Computing
forums (Emulators section), PeterJ's emulator comparison spreadsheet there,
the Fuse mailing lists on SourceForge, World of Spectrum's emulator list,
r/zxspectrum, r/emulation, r/RetroArch, r/SBCGaming, r/RetroidPocket, the
libretro Discord, Indie Retro News. A short before/after video (Total Eclipse,
Hard Drivin') would help.

## How game speed works

The design is described in the long comment at the top of the game speed
code in `spectrum.c` (`fuse/spectrum.c` in the core); read that first. The
code is in three files, kept identical in both repositories (in `fuse/` in
the core):

- `spectrum.c`: the controller (elastic frames, the governor, choosing
  between them, frame ends, traces), and in the core only, savestates.
- `loop_detect.c`: the loop detector. It's given the CPU's CALLs and
  backward jumps, and the frame ends, and knows nothing else: whether the
  lock is held (static mode) comes in through `loop_detect_hold()`. Each
  window it returns its best three candidates, whether the best also won
  the window before, whether the lock moved, and how often the locked loop
  went round; each backward jump that's the locked loop going round comes
  back as an event. `unittests/loopdetecttest.c` replays made-up CPU traces
  through it (`make check` on the desktop, `tools/loopdetect.sh` in the
  core).
- `gamespeed_pergame.c`: per-game settings (the file layer below).

In brief:

- **Target frame rate** (`settings_current.game_rate`, `--force-frame-rate`,
  core option `fuse_game_rate`: off or 4–60 fps). 0 is off. There used to be
  a separate Elastic Frames toggle; it was removed, since a target rate of 0
  means off. 4 fps is the minimum because Hard Drivin' needs 5.
- It chooses per game between two methods:
  - **Elastic frames**, for games that wait for the 50 Hz interrupt: a frame
    whose update runs past its end is lengthened until the update finishes,
    so the game doesn't miss the next interrupt.
  - **The governor**, for games that run their main loop flat out: frames
    are lengthened or shortened so updates come at the target rate.
- A loop detector finds the game's main loop once a second (a "window") from
  backward jumps; keyboard reads, memory writes and beeper use also feed in.
  The timer, ULA contention and sound (beeper and AY) follow the lengthened
  frames.
- **Dynamic Frame Method** (`game_speed_dynamic`, on by default,
  `--[no-]game-speed-dynamic`, core option `fuse_game_speed_dynamic`). Off
  ("static") fixes the method once the lock has held for
  `KEY_MODE_SETTLE_WINDOWS` with no change pending. After that the lock only
  moves after `FIXED_LOOP_STOPPED_WINDOWS` (10) windows with the loop
  stopped, or outward to an enclosing loop (`outside_lock` in
  `loop_detect.c`). Static
  mode also turns off resting, the beeper and outlier resets, the overrun
  checks and the safety net, and keeps the boost across lock moves. It was
  added for Total Eclipse, which slowed for 5+ seconds entering some rooms.
- **Per-game settings** (desktop): `fuse-gamespeed.cfg` next to the
  settings file, one line per game, `<fingerprint> <fps>[s] <name>` (`s` =
  static). Games are recognised by a fingerprint of their file. In the core,
  this file layer is off (no config directory), and per-game settings use
  RetroArch's **Manage Core Options → Save Game Options** instead.
- **Savestates** carry a game speed trailer, `GAME_SPEED_STATE_VERSION` 2.
  The loop detector, main loop and automatic mode parts are written in their
  1.10.1-smooth.1 layout (`struct game_speed_state_detect` and the two after
  it), so states move between that release and later cores; a change to the
  other structures changes the size, and the trailer is then ignored.
- **Logs** for bug reports: environment variables `FUSE_LOOP_TRACE` (once a
  second) and `FUSE_ELASTIC_TRACE` (every frame) set to file names.
- Game speed steps aside while a tape is playing, during RZX playback and in
  the debugger.

## Auto joystick

A joystick set to auto (core: the **Auto Joystick** port device on any
port; desktop: the Auto joystick type option, for joysticks 1 and 2 and the
keyboard joystick when its type isn't None, since then its keys type
letters) takes the type of whichever joystick the game reads, so
nobody has to know whether a game wants Kempston, Sinclair or Cursor. It's
a Kempston until the game shows otherwise (joystick 2 is left alone: it
only changes to Sinclair 2 for a two-player Interface 2 game), and the
Kempston interface is switched on when it's needed.

- `input_detect.c` (shared, like `loop_detect.c`) is given the ports the CPU
  reads and the frame ends, and memory to look at. Each window (a second)
  it counts the frames each source was read in: Kempston (0x1f), Fuller
  (0x7f, only with the box), and each keyboard half-row. What's read in 10
  frames or more is read steadily; a menu that polls everything is followed
  by the game reading only what was chosen, and the choice follows it once
  two windows in a row agree.
- Sinclair 1 (keys 6-0), Sinclair 2 (1-5) and Cursor (5-8, 0) share
  half-rows, so it looks at the code after each IN of 0xeffe or 0xf7fe for
  tests of single bits (BIT, AND with part of the keys, a carry test after a
  shift): key 9 tested means Sinclair 1, keys 1-4 Sinclair 2, single keys
  but neither means Cursor. Code that tests all the keys at once, or stores
  them for later, says nothing.
- A game reading six or more half-rows is scanning the keyboard
  (redefinable keys), and the half-rows say nothing then either. Reads
  during tape loading, RZX playback, the debugger and TR-DOS (whose disk
  controller is at 0x1f) are ignored.
- `peripherals/joystick_auto.c` connects it: `readport()` and the frame end
  call it while a joystick is on auto, and `joystick_set_type()` changes the
  type, moving held buttons over. `FUSE_INPUT_TRACE` set to a file name logs
  each window. `tools/inputdetect.sh` runs its tests.

## Building

### Desktop

`scripts/build-linux.sh [--ui gtk|sdl]` and
`scripts/build-windows.sh [--ui win32|sdl] [--sdl-dir DIR]` in the fuse-smooth
repo build libspectrum and Fuse Smooth and package the release. Mike set their
install prefixes to `$HOME/dev/linux-static` and `$HOME/dev/win64`. The
comments at the top of each list the packages needed. `INSTALL` item 3
describes the Windows cross-compile by hand.

Things learnt doing this:

- Linux: GTK 3 is the default UI. The release is relocatable: `fuse`,
  `roms/`, `lib/`, and `ui/widget/fuse.font` for the SDL UI. The settings
  file is `~/.config/fuse-emulator/fuserc`. A fresh git clone needs
  `autoreconf -f -i -I m4` (there's no `autogen.sh`), and bison and flex.
- Windows is cross-compiled with mingw-w64 on Debian/MX Linux: set
  `PKG_CONFIG_LIBDIR`; libspectrum with `--with-fake-glib --disable-shared`;
  Fuse with `CPPFLAGS=-DLIBSPECTRUM_EXPORTS` (else `__imp_` link errors) and
  `make LDFLAGS=-all-static` (libtool drops `-static`); then
  `make install-win32-strip DESTDIR=...`. That needs groff (not groff-base)
  and netpbm for the HTML manual, and `libz-mingw-w64-dev`. The third-party
  licence notices are copied from `/usr/share/doc`.
- Windows SDL build: `--without-win32 --with-sdl` (otherwise a mingw host
  picks the Win32 UI), with `SDL2_CFLAGS`/`SDL2_LIBS` pointing at
  SDL2-devel-2.32.10-mingw. SDL2.dll is shipped, and `install-win32` keeps
  SDL's entry in LICENSES only when SDL2.dll is present.
- Windows sound: Fuse 1.10.1's subframe audio made DirectSound crackle. The
  fix was backported from upstream (commit 6302a4e6, subframe output only for
  sdl/coreaudio/alsa). The win32sound driver runs music at half speed; don't
  use it.

### RetroArch core

See `tools/README.md`. `tools/android/setup.sh` once, then
`tools/build-core.sh` builds all four release zips. `src/version.c` is
generated from `etc/version.c.templ` with the HEAD commit hash, and the
version in the zip names comes from `fuse_smooth_libretro.info`.

The Windows DLL needs only KERNEL32 and msvcrt. It exports about 786 symbols
because `libspectrum.h` defines `LIBSPECTRUM_EXPORTS`, as upstream does; that
is harmless. The Windows core was never run in Claude's sessions (Wine didn't
work there).

## Testing

- `tools/regress.sh OLD.so NEW.so` compares two Linux cores on the test
  programs in `tools/testdata/`. Run it against the previous release's core
  after any change.
- `tools/loopdetect.sh` runs the loop detector's trace tests.
- `tools/inputdetect.sh` runs the joystick detector's tests (made-up port
  reads and code through `fuse/input_detect.c`).
- Setting `FUSE_LOOP_TRACE` and `FUSE_ELASTIC_TRACE` for both cores and
  comparing the logs is a stricter check of game speed decisions than
  `regress.sh`; testfe's `-savestate`/`-loadstate` check that one core's
  states load in another.
- `tools/armmatrix.sh` checks that arm64 and armv7 builds behave exactly as
  x86-64 does, under QEMU.
- The desktop builds were checked by running them under Xvfb, and by
  building from a fresh clone of Mike's tags.
- Mike tests on real hardware: Windows, Linux, and a Retroid Pocket Flip 2
  (Android) for the core.

## RetroArch and the Retroid Pocket Flip 2

- Mike's Retroid has RetroArch 1.16.0 installed separately from the Google
  Play version (1.22.2); the core works with it.
- The Retroid Launcher (github.com/971400352/RetroidLauncher) needs
  `"ROM":"{file.path}"` in the emulator's `paramJsonStr`, or RetroArch starts
  with no content ("No content: starting dummy core"). `LIBRETRO` must be the
  full path to the core's `.so`. The same fix made his Atari ST core
  auto-start too.
- On Android, RetroArch's core info folder is private, so installing
  `fuse_smooth_libretro.info` needs Settings → Directory → Core Info pointed
  somewhere writable first (see `tools/package/INSTALL.txt`). Without the
  .info file, Manage Cores shows no name and "License: N/A".
- Core options are stored per core name, so Fuse Smooth's options are
  separate from the original Fuse core's.

## Releasing

1. Bump the version. Desktop: `configure.ac` (`fuse_version`), `ChangeLog`,
   and the `.TH` line of `man/fuse.1`. Core: `fuse_smooth_libretro.info`
   (`display_version`, and the Fuse version in `description`),
   `src/config_fuse.h` (`PACKAGE_STRING`, `PACKAGE_VERSION`, `VERSION`;
   RetroArch shows this one), and `README.md`.
2. Commit and push the branch, then tag `vVERSION` with an annotated tag.
   To move a tag later: `git tag -f -a TAG` and `git push -f origin TAG`;
   other clones then need `git fetch --tags --force` (pull doesn't update
   tags).
3. Build the packages and create the GitHub releases from the existing tags.
   Titles used: "Fuse Smooth 1.10.1-smooth.1" and "Fuse Smooth libretro core
   1.10.1-smooth.1". The release notes cover features, a downloads table,
   installing, and the licence.

## Current state and next steps

**Fuse 1.10.2** was released upstream on 5 December 2026 (tag `fuse-1.10.2`
at github.com/fuse-emulator/fuse). Main changes: +2A/+3 floating bus,
per-joystick Y inversion, EmuZWin snapshots, an EDSK fix, separate ZX Printer
and serial/parallel printer controls, sound fixes (including the subframe
audio fix already backported), and a large restructuring that separates the
emulation core from the UIs, plus an optional Lua automation host. It needs
**libspectrum 1.9.0**.

A trial merge of `fuse-1.10.2` into fuse-smooth (not committed) gave 12
conflicting files:

- Text only: ChangeLog, README, configure.ac, man/fuse.1,
  data/win32/LICENSES.txt, data/win32/README-win32.txt.
- Code, all where game speed hooks into code upstream reorganised:
  - `settings.pl` and `menu.c`: saving the normal game speed settings around
    `settings_write_config` now has to go through upstream's new
    `fuse_engine_write_settings()` and settings lifecycle.
  - `tape.c` and `utils.c`: the per-game fingerprint hooks
    (`spectrum_gamespeed_fingerprint`, `spectrum_gamespeed_media`) are in
    file-opening code upstream rewrote.
  - `spectrum.c`: the reset hook (`game_speed_reset`,
    `gamespeed_machine_reset`, now in `gamespeed_pergame.c`) beside upstream's
    `keyboard_refresh_invalidate()`; keep both.
  - `fuse.h`: declarations side by side; keep both.
- Game speed's core files (sound, timer, Z80 core, machine code) merged
  without conflicts. `fuse.c` (upstream's main loop changes) also merged
  cleanly but needs checking, since game speed depends on frame timing.

Suggested plan, not yet agreed with Mike: merge 1.10.2 into the desktop
version and release 1.10.2-smooth.1 with libspectrum 1.9.0; keep the core on
1.10.1-smooth.1 for now, because updating it means changing its build file
lists for upstream's new source files and libspectrum 1.9.0, for little gain
in RetroArch.
