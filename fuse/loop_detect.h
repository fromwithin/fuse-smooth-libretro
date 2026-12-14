/* loop_detect.h: finding a game's main loop, for game speed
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

#ifndef FUSE_LOOP_DETECT_H
#define FUSE_LOOP_DETECT_H

#include "libspectrum.h"

/* The loop detector finds a game's main loop from the CPU's CALLs and
   backward jumps, looked at a window (WINDOW_FRAMES frames, a second) at a
   time, and locks onto it once it's sure. After that it says each time the
   locked loop goes round (a pass).

   It knows nothing of the emulated machine or of how game speed uses the
   loop: everything it needs comes in through these calls, so a recorded or
   made-up trace of CPU events can be replayed through it (see
   unittests/loopdetecttest.c). */

#define LOOP_DETECT_WINDOW_FRAMES 50
#define LOOP_DETECT_TABLE_SIZE 1024          /* must be a power of 2 */
#define LOOP_DETECT_KNOWN_LOOPS 4

/* A backward jump, with the shallowest stack depth it was taken at */
struct loop_detect_jump {
  int used;
  libspectrum_word from, to;
  libspectrum_word top_depth;         /* shallowest depth seen (SP - 1) */
  libspectrum_dword top_count;        /* times taken at that depth */
};

/* The detector's state. It's a plain structure (no pointers) so that it
   can be copied whole, as savestates do; but only loop_detect.c changes it,
   and other code reads it through the functions below */
struct loop_detector {

  /* This window's record */
  struct loop_detect_jump table[ LOOP_DETECT_TABLE_SIZE ];
  int used;
  int frames, halted, halted_last;    /* frames, and how many ended in HALT,
                                         this window (and last) */
  libspectrum_word last_to, last_from, last_sp;   /* last window's winner */
  /* The shallowest stack level a CALL has been made at, this window and
     last (as SP - 1, like the jump depths) */
  libspectrum_word call_top, call_top_last;
  int have_call_top, have_call_top_last;

  /* The lock: the game's main loop, jumping back from <from> to <to> with
     SP at <sp> */
  int locked;
  libspectrum_word from, to, sp;
  /* Main loops locked onto before, to switch straight back to one (title,
     play...) */
  struct { int used; libspectrum_word from, to, sp; }
    known[ LOOP_DETECT_KNOWN_LOOPS ];
  int known_next;
  libspectrum_dword last_pass_frame;  /* when it last went round, or was
                                         locked onto */
  int window_passes;                  /* times round this window */
  int stopped_windows;                /* windows running it hasn't gone round */

  /* Hold the lock (loop_detect_hold()) */
  int hold;
};

/* A loop that might be the main one */
struct loop_detect_candidate {
  libspectrum_word from, to;          /* jumps back from <from> to <to> */
  libspectrum_dword count;            /* times taken this window, at the top
                                         stack level */
  int encloses;                       /* other top-level loops inside it */
};

/* What a window found: returned by loop_detect_frame_end() as each one
   ends */
struct loop_detect_window {
  int frames;                         /* frames in the window */
  int halted;                         /* ...and how many ended in a HALT */

  /* The best three candidates for the main loop, best first, from the
     loops at the shallowest stack level: the more of the others a loop
     encloses the better, ties going to the wider loop */
  int ncand;                          /* loops at that level */
  int nbest;                          /* entries in best[] (up to 3) */
  struct loop_detect_candidate best[ 3 ];
  libspectrum_word sp;                /* SP at that level */

  /* How sure the detector is of best[ 0 ]: it also won the window before
     (the lock needs that, at much the same stack level) */
  int same;

  /* The lock has moved to best[ 0 ] at the end of this window */
  int lock_moved;
  /* Passes of the locked loop this window (before any move) */
  int passes;
};

/* What a backward jump was, for the lock */
typedef enum loop_detect_event {
  LOOP_DETECT_NONE = 0,
  LOOP_DETECT_PASS,         /* the locked loop has gone round */
  LOOP_DETECT_BACK,         /* the lock has moved back to a loop it held
                               before, which has just gone round */
} loop_detect_event;

/* Start again from scratch */
void loop_detect_reset( struct loop_detector *d );

/* While hold is non-zero (game speed's way of pacing the game is fixed),
   the lock is only let go once the loop has stopped for some time, or for
   a loop around it; not just because it has paused (a new room being
   drawn) */
void loop_detect_hold( struct loop_detector *d, int hold );

/* The CPU events. <frame> counts frames: the same count as is given to
   loop_detect_frame_end() */

/* A CALL, RST or interrupt has pushed onto the stack, leaving SP at <sp> */
void loop_detect_call( struct loop_detector *d, libspectrum_word sp );

/* A backward jump from <from> to <to> has been taken with SP at <sp> */
loop_detect_event loop_detect_jump( struct loop_detector *d,
                                    libspectrum_word from,
                                    libspectrum_word to,
                                    libspectrum_word sp,
                                    libspectrum_dword frame );

/* Frame <frame> has ended (<halted>: with the CPU HALTed). Returns non-zero
   if that ended a window, and fills in *window */
int loop_detect_frame_end( struct loop_detector *d, int halted,
                           libspectrum_dword frame,
                           struct loop_detect_window *window );

/* Reading the state */

/* A loop, jumping back from <from> to <to> with SP at <sp> */
struct loop_detect_loop {
  libspectrum_word from, to, sp;
};

/* Is there a lock? If so and <loop> isn't NULL, fills in which loop */
int loop_detect_locked( const struct loop_detector *d,
                        struct loop_detect_loop *loop );

/* The frame the locked loop last went round in, or was locked onto */
libspectrum_dword loop_detect_last_pass_frame( const struct loop_detector *d );

/* Frames so far in this window */
int loop_detect_window_frame( const struct loop_detector *d );

/* Frames that ended in a HALT, this window (last = 0) or last (last = 1) */
int loop_detect_halted( const struct loop_detector *d, int last );

#endif			/* #ifndef FUSE_LOOP_DETECT_H */
