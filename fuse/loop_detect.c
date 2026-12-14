/* loop_detect.c: finding a game's main loop, for game speed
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

/* A game's main loop is the outermost loop in its code: it calls
   everything else and nothing calls it, so it runs at the shallowest stack
   depth. Each time round, it takes a backward jump to its start. So we
   record every backward jump with the shallowest stack depth it was taken
   at, and once a window pick, from the jumps at the shallowest depth, the
   one whose address range encloses the most others (inner loops, wait
   loops). The lock goes to a loop that wins two windows running, at much
   the same stack level. */

#include "config.h"

#include <string.h>

#include "loop_detect.h"

/* Loops this close in stack level count as at the same level when the
   detector compares them (a game may come back to its main loop with a
   little more or less on the stack) */
#define LOOP_SP_SLACK 16

/* A main loop that's going round is kept unless a loop around it goes
   round at least this often (a second) */
#define LOOP_MIN_OUTER 3

/* While the lock is held, the main loop is only let go after it has
   stopped for this many windows (from a title screen into the game, say),
   not while the game draws a new room */
#define FIXED_LOOP_STOPPED_WINDOWS 10

/* Are these two stack levels close enough to count as the same? */
static int
sp_near( libspectrum_word sp, libspectrum_word level )
{
  int d = (int)sp - (int)level;
  return d >= -LOOP_SP_SLACK && d <= LOOP_SP_SLACK;
}

void
loop_detect_reset( struct loop_detector *d )
{
  memset( d, 0, sizeof( *d ) );
}

void
loop_detect_hold( struct loop_detector *d, int hold )
{
  d->hold = hold;
}

/* --- The lock ------------------------------------------------------------ */

/* Lock onto this loop; returns non-zero if the lock has moved */
static int
lock( struct loop_detector *d, libspectrum_word from, libspectrum_word to,
      libspectrum_word sp, libspectrum_dword frame )
{
  int i;

  for( i = 0; i < LOOP_DETECT_KNOWN_LOOPS; i++ )
    if( d->known[ i ].used && d->known[ i ].from == from &&
        d->known[ i ].to == to && d->known[ i ].sp == sp )
      break;
  if( i == LOOP_DETECT_KNOWN_LOOPS ) {
    d->known[ d->known_next ].used = 1;
    d->known[ d->known_next ].from = from;
    d->known[ d->known_next ].to = to;
    d->known[ d->known_next ].sp = sp;
    d->known_next = ( d->known_next + 1 ) % LOOP_DETECT_KNOWN_LOOPS;
  }

  if( d->locked && from == d->from && to == d->to && sp == d->sp ) return 0;

  d->locked = 1;
  d->from = from; d->to = to; d->sp = sp;
  d->stopped_windows = 0;
  d->last_pass_frame = frame;
  return 1;
}

/* The locked loop has gone round once */
static void
lock_pass( struct loop_detector *d, libspectrum_dword frame )
{
  d->window_passes++;
  d->last_pass_frame = frame;
}

/* Is this loop outside the locked one: at a shallower stack level, or
   around it at the same level? */
static int
outside_lock( const struct loop_detector *d, libspectrum_word from,
              libspectrum_word to, libspectrum_word sp )
{
  if( sp_near( sp, d->sp ) )
    return to <= d->to && d->from <= from;
  return sp > d->sp;
}

/* A jump that isn't the locked loop's: if it's a loop we've locked onto
   before, going round again while the current one has stopped (back in play
   after a game-over screen, say), switch straight back to it rather than
   wait two seconds to find it again. Not to one deeper in the stack than
   the current loop, though: that's more likely something the game is doing
   inside its main loop, which the detector once mistook for it. Returns
   non-zero if the lock has moved back */
static int
back_to_known( struct loop_detector *d, libspectrum_word from,
               libspectrum_word to, libspectrum_word sp,
               libspectrum_dword frame )
{
  int i;

  if( !d->locked ||
      frame - d->last_pass_frame <= 10 ||
      ( sp < d->sp && !sp_near( sp, d->sp ) ) ) return 0;

  /* While the lock is held, hold on to the main loop for longer, unless
     this one is around it (the main loop we had was one inside the game's
     real one) */
  if( d->hold &&
      d->stopped_windows < FIXED_LOOP_STOPPED_WINDOWS &&
      !outside_lock( d, from, to, sp ) ) return 0;

  for( i = 0; i < LOOP_DETECT_KNOWN_LOOPS; i++ )
    if( d->known[ i ].used && d->known[ i ].from == from &&
        d->known[ i ].to == to && d->known[ i ].sp == sp ) {
      lock( d, from, to, sp, frame );
      lock_pass( d, frame );
      return 1;
    }

  return 0;
}

/* --- The CPU events ------------------------------------------------------ */

void
loop_detect_call( struct loop_detector *d, libspectrum_word sp )
{
  libspectrum_word depth = sp - 1;

  if( !d->have_call_top || depth > d->call_top ) {
    d->call_top = depth;
    d->have_call_top = 1;
  }
}

loop_detect_event
loop_detect_jump( struct loop_detector *d, libspectrum_word from,
                  libspectrum_word to, libspectrum_word sp,
                  libspectrum_dword frame )
{
  /* SP - 1 so that SP = 0 (stack at the very top of RAM) counts as the
     shallowest */
  libspectrum_word depth = sp - 1;
  loop_detect_event event = LOOP_DETECT_NONE;
  unsigned i, n;

  if( d->locked && from == d->from && to == d->to && sp == d->sp ) {
    lock_pass( d, frame );
    event = LOOP_DETECT_PASS;
  } else if( back_to_known( d, from, to, sp, frame ) ) {
    event = LOOP_DETECT_BACK;
  }

  /* Ignore jumps while the stack is pointed into screen memory: that's a
     game drawing with PUSH, not a real stack */
  if( sp >= 0x4000 && sp < 0x5b00 ) return event;

  /* ...or anywhere above the real stack, as found from CALLs */
  if( d->have_call_top || d->have_call_top_last ) {
    libspectrum_word top = d->call_top;
    if( !d->have_call_top ||
        ( d->have_call_top_last && d->call_top_last > top ) )
      top = d->call_top_last;
    if( depth > top + 2 ) return event;
  }

  i = ( ( from * 31u ) ^ to ) & ( LOOP_DETECT_TABLE_SIZE - 1 );
  for( n = 0; n < LOOP_DETECT_TABLE_SIZE;
       n++, i = ( i + 1 ) & ( LOOP_DETECT_TABLE_SIZE - 1 ) ) {
    struct loop_detect_jump *j = &d->table[ i ];

    if( !j->used ) {
      if( d->used >= LOOP_DETECT_TABLE_SIZE * 3 / 4 ) return event;
      j->used = 1; j->from = from; j->to = to;
      j->top_depth = depth; j->top_count = 1;
      d->used++;
      return event;
    }

    if( j->from == from && j->to == to ) {
      if( depth > j->top_depth ) {
        j->top_depth = depth; j->top_count = 1;
      } else if( depth == j->top_depth ) {
        j->top_count++;
      }
      return event;
    }
  }

  return event;
}

/* --- Once a window ------------------------------------------------------- */

static int
loop_encloses( const struct loop_detect_jump *outer,
               const struct loop_detect_jump *inner )
{
  return outer->to <= inner->to && inner->from <= outer->from;
}

/* The best three candidates for the main loop this window, from the jumps at
   the shallowest stack level: the more other jumps a loop encloses the
   better, ties going to the wider loop */
static int
candidates( struct loop_detector *d, struct loop_detect_jump *cand[ 3 ],
            int score[ 3 ], libspectrum_word *top_ptr )
{
  libspectrum_word top = 0;
  int i, k, c, ncand = 0;

  cand[ 0 ] = cand[ 1 ] = cand[ 2 ] = NULL;
  score[ 0 ] = score[ 1 ] = score[ 2 ] = -1;

  for( i = 0; i < LOOP_DETECT_TABLE_SIZE; i++ )
    if( d->table[ i ].used && d->table[ i ].top_depth > top )
      top = d->table[ i ].top_depth;

  for( i = 0; i < LOOP_DETECT_TABLE_SIZE; i++ ) {
    struct loop_detect_jump *a = &d->table[ i ];
    int s = 0;

    if( !a->used || a->top_depth != top ) continue;
    ncand++;

    for( k = 0; k < LOOP_DETECT_TABLE_SIZE; k++ ) {
      struct loop_detect_jump *b = &d->table[ k ];
      if( b != a && b->used && b->top_depth == top && loop_encloses( a, b ) )
        s++;
    }

    for( c = 0; c < 3; c++ ) {
      if( s > score[ c ] ||
          ( s == score[ c ] &&
            ( a->from - a->to ) > ( cand[ c ]->from - cand[ c ]->to ) ) ) {
        for( k = 2; k > c; k-- ) {
          cand[ k ] = cand[ k - 1 ]; score[ k ] = score[ k - 1 ];
        }
        cand[ c ] = a; score[ c ] = s;
        break;
      }
    }
  }

  *top_ptr = top;
  return ncand;
}

/* May the lock move to this window's winner? Freely if the locked loop
   has stopped; but while it's still going round, only to a loop outside it
   (at a shallower stack level, or around it at the same level) that itself
   goes round often enough to be a main loop (not, say, a jump back to the
   start once a level) */
static int
lock_may_move( const struct loop_detector *d,
               const struct loop_detect_jump *cand,
               libspectrum_word sp_level )
{
  if( !d->locked ) return 1;

  /* While the lock is held, a pause in the main loop (a new room being
     drawn) doesn't make some other loop the main one, unless it goes on for
     long enough to be a different part of the game */
  if( !d->window_passes ) {
    if( !d->hold || d->stopped_windows >= FIXED_LOOP_STOPPED_WINDOWS )
      return 1;
  }

  if( cand->top_count < LOOP_MIN_OUTER ) return 0;
  return outside_lock( d, cand->from, cand->to, sp_level );
}

static void
window_end( struct loop_detector *d, libspectrum_dword frame,
            struct loop_detect_window *w )
{
  struct loop_detect_jump *cand[ 3 ];
  int score[ 3 ];
  libspectrum_word top;
  int c;

  w->frames = d->frames;
  w->halted = d->halted;
  w->passes = d->window_passes;
  w->same = w->lock_moved = 0;

  if( d->locked && !d->window_passes )
    d->stopped_windows++;
  else
    d->stopped_windows = 0;

  w->ncand = candidates( d, cand, score, &top );
  w->sp = ( top + 1 ) & 0xffff;
  for( c = 0; c < 3 && cand[ c ]; c++ ) {
    w->best[ c ].from = cand[ c ]->from;
    w->best[ c ].to = cand[ c ]->to;
    w->best[ c ].count = cand[ c ]->top_count;
    w->best[ c ].encloses = score[ c ];
  }
  w->nbest = c;

  /* Lock onto the main loop when the same loop, at the same stack level,
     wins two windows running (a stack being used for drawing moves about)
     and it's in RAM (not a ROM loop such as BASIC's) */
  if( cand[ 0 ] ) {
    w->same = cand[ 0 ]->to == d->last_to && cand[ 0 ]->from == d->last_from;
    if( w->same && sp_near( w->sp, d->last_sp ) &&
        cand[ 0 ]->to >= 0x4000 && lock_may_move( d, cand[ 0 ], w->sp ) )
      w->lock_moved = lock( d, cand[ 0 ]->from, cand[ 0 ]->to, w->sp, frame );
    d->last_sp = w->sp;
  }

  /* Two windows running means adjacent ones: a window with no winner
     forgets the last one. 0 can't match, as a winner's jump goes backward */
  d->last_to = cand[ 0 ] ? cand[ 0 ]->to : 0;
  d->last_from = cand[ 0 ] ? cand[ 0 ]->from : 0;

  /* Start the next window */
  memset( d->table, 0, sizeof( d->table ) );
  d->used = 0;
  d->halted_last = d->halted;
  d->frames = d->halted = 0;
  d->call_top_last = d->call_top;
  d->have_call_top_last = d->have_call_top;
  d->have_call_top = 0;
  d->window_passes = 0;
}

int
loop_detect_frame_end( struct loop_detector *d, int halted,
                       libspectrum_dword frame,
                       struct loop_detect_window *window )
{
  d->frames++;
  if( halted ) d->halted++;
  if( d->frames < LOOP_DETECT_WINDOW_FRAMES ) return 0;

  window_end( d, frame, window );
  return 1;
}

/* --- Reading the state --------------------------------------------------- */

int
loop_detect_locked( const struct loop_detector *d,
                    struct loop_detect_loop *loop )
{
  if( d->locked && loop ) {
    loop->from = d->from;
    loop->to = d->to;
    loop->sp = d->sp;
  }
  return d->locked;
}

libspectrum_dword
loop_detect_last_pass_frame( const struct loop_detector *d )
{
  return d->last_pass_frame;
}

int
loop_detect_window_frame( const struct loop_detector *d )
{
  return d->frames;
}

int
loop_detect_halted( const struct loop_detector *d, int last )
{
  return last ? d->halted_last : d->halted;
}
