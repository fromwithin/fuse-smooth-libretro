# fuse-smooth-libretro

The RetroArch core of Fuse Smooth: the Fuse ZX Spectrum emulator with game
speed control (games held to a steady target frame rate). The desktop
emulator is github.com/fromwithin/fuse-smooth; the game speed code is shared
(`fuse/spectrum.c` here, `spectrum.c` there).

Read `tools/HANDOVER.md` before starting: it covers how game speed works,
both repositories, building and releasing on every platform, testing, and
where work stands. `tools/README.md` explains the build and test tools.

## Rules

- Ask Mike before any full recompile or release rebuild: he may have more
  changes to add first.
- Build with `tools/build.py` / `tools/build-core.sh`, not the Makefile
  inherited from upstream fuse-libretro.
- After changing core code, run `tools/regress.sh` against the previous
  release's Linux core, and explain any case that shows DIFF.
- Settings that have been in a public release need handling if they change
  or go; ones that never shipped can simply be removed.

## Quick reference

```sh
tools/build-core.sh linux                  # build and package one target
tools/android/setup.sh                     # once, before Android targets
tools/regress.sh OLD.so NEW.so             # compare two cores' behaviour
```

The version number is in `fuse_smooth_libretro.info` (`display_version`,
`description`), `src/config_fuse.h` (`PACKAGE_STRING`, `PACKAGE_VERSION`,
`VERSION`) and `README.md`.
