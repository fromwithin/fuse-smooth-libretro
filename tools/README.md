# Build and test tools

Scripts for building the core's release zips for every platform from Linux,
and for checking that a change hasn't altered how the core behaves. They
build without the core's Makefile and without the Android NDK.

Everything they make goes in a work directory, `~/fuse-smooth-work` unless
`WORK` is set. Run them from anywhere; they find the source tree themselves.

## Building release cores

```sh
tools/android/setup.sh            # once, for the Android targets
tools/build-core.sh               # all four release zips, in $WORK/pkg
tools/build-core.sh linux windows # or just some targets
```

Targets: `linux`, `windows`, `android-arm64`, `android-armv7`, and
`qemu-arm64`/`qemu-armv7` (Linux ARM builds for `armmatrix.sh`).

The zips are named from `display_version` in `fuse_smooth_libretro.info`, so
update that first for a new version. Each holds the core, the `.info` file
and `package/INSTALL.txt`.

Packages needed (Debian/Ubuntu names):

| For | Packages |
|---|---|
| Linux | `gcc python3 zip` |
| Windows | `gcc-mingw-w64-x86-64` |
| Android | `clang lld llvm git` |
| ARM tests | `qemu-user libc6-dev-arm64-cross libc6-dev-armhf-cross gcc-aarch64-linux-gnu gcc-arm-linux-gnueabihf` |

## Android without the NDK

`android/setup.sh` downloads bionic (Android's C library) at a fixed commit
and LLVM's compiler-rt builtins at llvmorg-18.1.8, then builds a "link kit"
in `$WORK/android`: the C headers, stub `libc`/`libm`/`libdl` holding the
symbols an API 21 (Android 5.0) NDK would offer (`android/mkstubs.py`, from
bionic's `*.map.txt` files), the crt objects and the builtins library. The
downloaded sources are only compiled, never run.

`android/linkandroid.sh` links with 16 KB page alignment (needed on Android
15+), both ELF hash styles, BIND_NOW and no text relocations.
`build-core.sh` checks for text relocations.

## Testing

`testfe.c` is a minimal headless libretro frontend: it loads a core and some
content, runs it for a number of frames with the core options you give, and
prints statistics (audio per frame, video hashes, and a counter the test
programs keep at 0x9000, which shows the game's update rate). It can also
check savestates and reloading. Its options are at the top of the file.

```sh
tools/regress.sh OLD.so NEW.so   # compare two x86-64 Linux cores
tools/armmatrix.sh               # compare x86-64 with arm64 and armv7 under QEMU
tools/loopdetect.sh              # the loop detector's trace tests
tools/inputdetect.sh             # the joystick detector's tests
```

Both run the cases in `cases.sh` and compare output line for line, so they
show any change in game speed timing, sound, video or savestates. Use
`regress.sh` with the previous release's Linux core to check that a change
only alters what it's meant to. Add cases to `cases.sh` as needed.

`testdata/` holds the test programs. They're tiny Spectrum programs written
to exercise game speed, not real games:

| File | What it does | Made with |
|---|---|---|
| `slow.sna` | Waits for the interrupt each pass, and needs more than a frame's work every other pass (elastic frames) | `mksna.py slow.sna 1700 80` |
| `beep.sna` | As `slow.sna`, toggling the beeper while it works | `mksna.py beep.sna 1700 80 beep` |
| `3d.sna` | A flat-out main loop like a 3D game, with a slow "room change" every 16 passes (the governor, and the Dynamic Frame Method option) | `mk3d.py 3d.sna` |
| `3dh.sna` | As `3d.sna`, pausing with HALTs at each room change, like a fade | an earlier `mk3d.py` |
| `ay.sna` | AY tones on two chips (TurboSound), for stereo checks | `mkay.py ay.sna` |
| `tone.sna` | One AY tone, then HALTs for ever | an earlier `mkay.py` |
| `prog.tap` | A BASIC program that loads and runs, for tape loading | `mktap.py prog.tap` |
| `prog.tzx`, `prog.zip` | The same program as a TZX file, and `prog.tap` in a zip | converted from `prog.tap` |

The generators are in `testgen/`, and each documents its options. Where a
generator has changed since, the file in `testdata/` is the reference.

## Other files

- `build.py`: compiles the sources listed in `build/Makefile.common` (read as
  text) in parallel, and links Linux and Windows cores. It also writes the
  generated `fuse/config.h`, `libspectrum/config.h` and `src/version.c`.
  Settings are environment variables, documented at the top of the file;
  for example `EXTRA="-fsanitize=address" LDEXTRA="-fsanitize=address"`
  builds a core for AddressSanitizer.
- `HANDOVER.md`: notes on the project for whoever works on it next.
