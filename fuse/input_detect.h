/* input_detect.h: working out which joystick a game is reading
   Copyright (c) 2026 Mike Clarke

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; either version 2 of the License, or
   (at your option) any later version.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License along
   with this program; if not, write to the Free Software Foundation, Inc.,
   51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.

*/

#ifndef FUSE_INPUT_DETECT_H
#define FUSE_INPUT_DETECT_H

#include "libspectrum.h"

/* The input detector works out which joystick interface a game is using,
   from the ports it reads, so that a joystick set to "auto" can be given
   that type.

   Every interface is read differently:

     Kempston     port 0x1f (A5, A6 and A7 low; A0 high)
     Fuller       port 0x7f
     Sinclair 1   keyboard half-row 0xeffe, keys 6 7 8 9 0 (all five bits)
     Sinclair 2   keyboard half-row 0xf7fe, keys 1 2 3 4 5 (all five bits)
     Cursor       keys 5 (half-row 0xf7fe, bit 4) and 6 7 8 0 (half-row
                  0xeffe, all but bit 1: key 9 isn't used)

   A game's menu often reads all of them, so it's what the game reads
   steadily, frame after frame, that counts, judged a window (a second) at
   a time; and the choice only changes when two windows in a row agree.
   Sinclair and Cursor share half-rows, so for those the code after the IN
   instruction is looked at, to see which bits the game tests (see
   input_detect_bits()).

   It knows nothing of the emulated machine: everything comes in through
   these calls, and memory is read through a function it's given, so
   made-up reads can be replayed through it (see
   unittests/inputdetecttest.c). */

#define INPUT_DETECT_WINDOW_FRAMES 50

/* A source of input is read steadily if it's read in at least this many
   frames of a window: a game updating at 10 fps or more */
#define INPUT_DETECT_STEADY_FRAMES 10

/* Windows in a row that must agree before the choice changes */
#define INPUT_DETECT_AGREE_WINDOWS 2

/* If a game steadily reads this many half-rows or more, it's scanning the
   whole keyboard (redefinable keys) and its half-rows say nothing about a
   joystick */
#define INPUT_DETECT_SCAN_ROWS 6

/* The joystick types. The values are the same as Fuse's joystick_type_t */
typedef enum input_detect_type {
  INPUT_DETECT_NONE = 0,
  INPUT_DETECT_CURSOR = 1,
  INPUT_DETECT_KEMPSTON = 2,
  INPUT_DETECT_SINCLAIR1 = 3,
  INPUT_DETECT_SINCLAIR2 = 4,
  INPUT_DETECT_FULLER = 7,
} input_detect_type;

/* Sources of input, as bits of a frame's or window's record */
#define INPUT_DETECT_SOURCE_ROW( row ) ( 1 << ( row ) )  /* half-row 0-7 */
#define INPUT_DETECT_SOURCE_KEMPSTON 0x100
#define INPUT_DETECT_SOURCE_FULLER   0x200
#define INPUT_DETECT_SOURCES 10

/* The half-rows the joysticks use: high byte 0xf7 (keys 1-5) and 0xef
   (keys 0-6) */
#define INPUT_DETECT_ROW_15 3
#define INPUT_DETECT_ROW_60 4

/* Reads memory, for looking at the code after an IN */
typedef libspectrum_byte (*input_detect_peek_fn)( libspectrum_word address );

/* What a window found */
struct input_detect_window {
  int frames;                         /* frames in the window */
  /* Frames each source was read in: half-rows 0-7, Kempston, Fuller */
  int seen[ INPUT_DETECT_SOURCES ];
  /* The bits seen tested after reads of each half-row (0: none seen) */
  libspectrum_byte row_bits[ 8 ];
  /* What the window says, for joysticks 1 and 2 (INPUT_DETECT_NONE: it
     can't tell) */
  input_detect_type says[ 2 ];
  /* The choice has changed at the end of this window */
  int changed;
};

/* A cache of input_detect_bits() results, by the address after the IN */
#define INPUT_DETECT_CACHE_SIZE 16  /* must be a power of 2 */

/* The detector's state: a plain structure (no pointers), changed only by
   input_detect.c */
struct input_detector {

  /* This frame's and window's record */
  int frame_sources;                  /* sources read this frame */
  int frames;                         /* frames so far this window */
  int seen[ INPUT_DETECT_SOURCES ];
  libspectrum_byte row_bits[ 8 ];

  /* What the windows say, and for how many in a row */
  input_detect_type says[ 2 ];
  int agree;

  /* The choice, for joysticks 1 and 2 (INPUT_DETECT_NONE: none made yet) */
  input_detect_type choice[ 2 ];

  /* Fuller box present: if not, port 0x7f isn't a joystick */
  int fuller;

  struct {
    int used;
    libspectrum_word pc;
    libspectrum_byte bits;
  } cache[ INPUT_DETECT_CACHE_SIZE ];
};

/* Start again from scratch */
void input_detect_reset( struct input_detector *d );

/* Is a Fuller box connected? (It's off until said otherwise) */
void input_detect_fuller( struct input_detector *d, int present );

/* The CPU has read <port>; <pc> is the address of the instruction after
   the IN */
void input_detect_read( struct input_detector *d, libspectrum_word port,
                        libspectrum_word pc, input_detect_peek_fn peek );

/* A frame has ended. Returns non-zero if that ended a window, and fills in
   *window */
int input_detect_frame_end( struct input_detector *d,
                            struct input_detect_window *window );

/* The choice for joystick <which> (0 or 1): INPUT_DETECT_NONE if none has
   been made yet */
input_detect_type input_detect_choice( const struct input_detector *d,
                                       int which );

/* Which bits of the value an IN instruction read does the code after it
   test? <pc> is the address after the IN. Returns 0 if it can't tell, which
   includes when the value is stored for testing later. Only exported for
   the tests */
libspectrum_byte input_detect_bits( libspectrum_word pc,
                                    input_detect_peek_fn peek );

/* A joystick type's name, for logs */
const char *input_detect_name( input_detect_type type );

#endif			/* #ifndef FUSE_INPUT_DETECT_H */
