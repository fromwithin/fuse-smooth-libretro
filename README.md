# fuse-smooth-libretro

**fuse-smooth-libretro** is the RetroArch core of [fuse-smooth](https://github/fromwithin/fuse-smooth), which is Fuse with an additional feature that attempts to lock games to a user-specified frame rate to remove the slowdown in games that drop frames when the screen is busy, or play them at a steady rate (see Core Options below). It is based on [fuse-libretro](https://github.com/libretro/fuse-libretro), updated from Fuse 1.6.0 to 1.10.1 and libspectrum 1.8.0.

The core is built as `fuse_smooth_libretro` and reports itself as "Fuse Smooth", so it installs alongside the official Fuse core, keeps its own core options, overrides, saves and states, and is not replaced by RetroArch's core updater. To install it, copy the built core into RetroArch's `cores` folder and `fuse_smooth_libretro.info` into its `info` folder (both folders are listed under Settings > Directory).

Version numbers follow fuse-smooth: `1.10.1-smooth.1` is Fuse 1.10.1 with the first fuse-smooth release.

**Original fuse-libretro readme follows with updated version numbers.**

**fuse-libretro** is a perpetual *work in progress* port of the [Fuse Unix Spectrum Emulator](http://fuse-emulator.sourceforge.net/) to [libretro](http://www.libretro.com/). The port was originally developed on Windows with MinGW (32 bits), but it's known to compile and run on Linux x86/x64 and ARM and other systems. **fuse-libretro** has been tested with the latest RetroArch releases and some [Lakka](http://www.lakka.tv/) builds.

## Games

There are hundreds of free, legally available ZX Spectrum games at [World of Spectrum](http://www.worldofspectrum.org/). You should start at the [Visitor Voted Top 100 Best Games](http://www.worldofspectrum.org/bestgames.html).

## Emulated Machines

1. Spectrum 48K
1. Spectrum 48K (NTSC)
1. Spectrum 128K
1. Spectrum +2
1. Spectrum +2A
1. Spectrum +3
1. Spectrum +3e
1. Spectrum SE
1. Timex TC2048
1. Timex TC2068
1. Timex TS2068
1. Spectrum 16K
1. Pentagon 128K (needs `128p-0.rom`, `128p-1.rom`, and `trdos.rom`)
1. Pentagon 512K (needs `128p-0.rom`, `128p-1.rom`, `gluck.rom`, and `trdos.rom`)
1. Pentagon 1024 (needs `128p-0.rom`, `128p-1.rom`, `gluck.rom`, and `trdos.rom`)
1. Scorpion 256K (needs `256s-0.rom`, `256s-1.rom`, `256s-2.rom`, and `256s-3.rom`)

The last four machines need additional ROMs to work. Create a `fuse` folder inside the `system` folder, download the required ROMs and put them into that folder.

The port correctly loads and runs many games in all supported formats. If you wish to report an issue with a specific game, please include a link to the exact file you used (e.g., `.tap`, `.tzx`, etc.) 

## Core Options

The core options available on the frontend are:

* Model (Spectrum 16K|Spectrum 48K|Spectrum 48K (NTSC)|Spectrum 128K|Spectrum +2|Spectrum +2A|Spectrum +3|Spectrum +3e|Spectrum SE|Timex TC2048|Timex TC2068|Timex TS2068|Spectrum 16K|Pentagon 128K|Pentagon 512K|Pentagon 1024|Scorpion 256K): Set the machine to emulate. Note that the this setting will have effect only when a new content is loaded
* Hide video border (enabled|disabled): Hides the video border, making the game occupy the entire screen area
* Tape Fast Load (enabled|disabled): Instantly loads tape files if enabled, or disabled it to see the moving horizontal lines in the video border while the game loads
* Tape Load Sound (enabled|disabled): Outputs the tape sound if fast load is disabled
* Speaker Type (tv speaker|beeper|unfiltered|automatic): Applies an audio filter (libretro should allow for audio filters on the frontend). Automatic picks what the model had: the beeper for the 16K/48K and Timex machines, a TV speaker for the others
* AY Stereo Separation (none|acb|abc): The AY sound chip stereo separation (whatever it is)
* TurboSound (disabled|enabled): Emulates a second AY-8910 chip (classic NedoPC protocol), giving 6 sound channels instead of 3. Only used by software written for it
* Target Frame Rate (off|4 ... 60): Holds the game to this many updates a second, removing slowdown when the screen is busy. Set it to the speed the game runs at when the screen is quiet (often 25 or 50; Hard Drivin' 5). Games that wait for the 50 Hz interrupt get elastic frames: a frame whose update runs past its end is lengthened until the update finishes, so the game doesn't miss the next interrupt. Games that don't are given more or less CPU time a frame to suit. The sound follows the game's speed. Not used while a tape is playing, during RZX playback or in the debugger. Off plays games at their original speed. Use your frontend's per-game core options (Manage Core Options > Save Game Options in RetroArch) to keep a rate for a particular game
* Dynamic Frame Method (enabled|disabled): With a target set, keeps checking how the game runs and changes the way it is paced when that changes, holding the speed-up back while the game seems to be doing something other than its usual updates. Disabled fixes the way of pacing the game once it has been worked out, a few seconds after the game starts, and never holds the speed-up back: try it for a game that still slows down in places, such as a 3D game that is slow to draw some rooms
* Transparent Keyboard Overlay (enabled|disabled): If the keyboard overlay is transparent or opaque
* Time to Release Key in ms (100|300|500|1000): How much time to keep a key pressed before releasing it (used when a key is pressed using the keyboard overlay)
* Kempston Mouse Swap Buttons (disabled|enabled): Swaps the left and right Kempston Mouse button mapping

## Input Devices

There are seven types of joysticks emulated:

1. Cursor
1. Kempston
1. Sinclair 1
1. Sinclair 2
1. Timex 1
1. Timex 2
1. Fuller Joystick

Users 1, 2 and 3 can also choose **Auto Joystick**: the core watches which ports the game reads and changes the joystick to that type, showing a message when it does. Until it knows, the joystick is a Kempston (user 2's only changes for a two-player Interface 2 game, to Sinclair 2). It goes by what the game reads steadily, so select the joystick in the game's menu as usual (with the on-screen keyboard if need be), and the joystick follows a second or two into the game. It can't tell when a game reads the whole keyboard (redefinable keys) or reads keys 1-5 and 6-0 for later in a way it can't follow; the joystick then stays as it was. Set the environment variable `FUSE_INPUT_TRACE` to a file name for a log of what it sees each second.

Users can configure their joystick types in the input configuration on the front end. However, **fuse-libretro** allows for two joysticks at maximum so only users one and two can actually use theirs in the emulation.

Users 1 and 2 can choose any of the joysticks as their device types, user 3 can only choose the Sinclair Keyboard.

Buttons A, X and Y are mapped to the joystick's fire button, and button B is mapped to the UP directional button. Buttons L1 and R1 are mapped to RETURN and SPACE, respectively. The SELECT button brings up the embedded, on-screen keyboard which is useful if you only have controllers attached to your box.

There are some conflicts in the way the input devices interact because of the use of the physical keyboard keys as joystick buttons. For a good gaming experience, set the user device types as follows:

* For joystick games: Set user 1 to a joystick type. Optionally, set user 2 to another joystick type (local cooperative games). Set user 3 to none. This way, you can use L1 as RETURN, R1 as SPACE, and SELECT to bring the embedded keyboard.
* For keyboard games: Set users 1 and 2 to none, and user 3 to Sinclair Keyboard. You won't have any joystick and the embedded keyboard won't work, but the entire physical keyboard will be available for you to type in those text adventure commands.

If you set a joystick along with the keyboard, the joystick will work just fine except for the bindings to RETURN and SPACE, and the keyboard won't register the keys assigned to the Cursor joystick, or to the L1 and R1 buttons for all other joystick types.

Any of the three users can also be set to the "Kempston Mouse" device type instead. The mouse's left and right buttons map to the host mouse's left and right buttons (see the "Kempston Mouse Swap Buttons" core option to swap them); relative motion drives the Kempston Mouse position directly. Since Kempston Mouse is a single peripheral (not per-player), only set one user to it at a time.

If the pointer doesn't seem to do anything even though it's set to Kempston Mouse, check RetroArch's own **Settings > Input > Port *N* Controls > Mouse Index** for that user. Users 2+ default to expecting a second, third, etc. physical mouse (mouse index 1, 2, ...); on a machine with only one physical mouse, point that setting back to index 0.

## Supported Formats

Fuse can load a number of different file formats. For now, **fuse-libretro** only loads `tzx`, `tap`, `z80`, `rzx`, `scl`, `trd`, and `dsk` files. This decision is somewhat arbitrary (it depends if I can find a file that I can be sure is not corrupted), so feel free to bug me to add other extensions. Please do so via issues here on GitHub.

### Multi-disk games

Some Beta 128 disk interface games (TR-DOS `.trd`/`.scl`) span more than one disk and prompt you to swap disks mid-game (e.g. *Black Raven*, *UFO 2: Devils of Abyss*). Load these via an `.m3u` playlist listing each disk image path on its own line, and use your frontend's Disk Control menu (in RetroArch: Quick Menu > Disk Control) to eject and swap to the next disk when the game asks for it.

Note: disk writes are kept in memory only. Nothing is ever written back to your image files, and swapping a disk out discards any unsaved in-game changes to it (in-game disk saves do not survive a swap or closing the core). This has always been true of this core; the Disk Control menu just makes it visible.

## Save States

Supported, including rewind, run-ahead and netplay. Each state carries the game speed state as well as the machine's, so they keep working across state loads.

## Setup

1. Compile **fuse-libretro** with `make -f Makefile.libretro`
1. Copy the resulting `fuse_libretro.dll` or `fuse_libretro.so` into the `cores` folder of your libretro frontend
1. Profit!

> It's *not* necessary to copy files to the `system` folder of your libretro frontend anymore! All supporting files are baked into the core, except ROMs for the more exotic Spectrum clones (see Emulated Machines.)

## Versions

Versions that are being used to build and test **fuse-libretro**:

* [Fuse 1.10.1](https://sourceforge.net/projects/fuse-emulator/files/fuse/1.10.1/), with the core's own changes and the fuse-smooth game speed patch
* [libspectrum 1.8.0](https://sourceforge.net/projects/fuse-emulator/files/libspectrum/1.8.0/)
* zlib 1.2.8
* bzip2 1.0.6

## TODO

See the open issues.

## Bugs

Many, probably. Open issues or send pull requests.

## License

GNU GPLv3.0
