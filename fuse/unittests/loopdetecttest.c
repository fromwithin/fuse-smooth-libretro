/* loopdetecttest.c: replay CPU traces through game speed's loop detector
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

/* usage: loopdetecttest [-v] [TRACE-FILE...]

   With no files, runs the traces built in below. -v prints each window's
   result as it ends.

   A trace is a made-up run of CPU events, a line each:

     call SP                a CALL that leaves SP at SP
     loop TO FROM SP [N]    a backward jump from FROM to TO with SP at SP,
                            N times (default 1)
     frame [halt] [N]       N frames end (default 1); "halt": in a HALT
     hold 0|1               loop_detect_hold()
     repeat N ... end       the lines between, N times (they may nest)
     expect lock TO FROM SP the lock is on this loop
     expect nolock          there's no lock
     expect best TO FROM    the last window's best candidate
     expect none            the last window had no candidates
     expect same 0|1        ...and whether it also won the window before
     expect passes N        LOOP_DETECT_PASS events since the last check
     expect back N          LOOP_DETECT_BACK events since the last check
     expect moves N         lock moves at window ends since the last check
     expect windows N       windows ended so far
     # ...                  a comment

   Addresses and SP are hex, counts decimal. The frame count passed to the
   detector starts at 0 and goes up by one per frame, like
   frames_since_reset. */

#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "loop_detect.h"

/* A main loop at 8000-8100 with SP at ff00. Each pass calls a routine
   (SP fefe) with a loop of its own, and is a frame long */
#define GAME_A \
  "call fefe\n" \
  "loop 8010 8020 fefe 20\n" \
  "loop 8000 8100 ff00\n" \
  "frame\n"

/* Another one: 9000-9200, with SP at ff00 too */
#define GAME_B \
  "call fefe\n" \
  "loop 9010 9020 fefe 20\n" \
  "loop 9000 9200 ff00\n" \
  "frame\n"

static const struct { const char *name, *trace; } builtin[] = {

  { "locks after two windows",
    "repeat 50\n" GAME_A "end\n"
    "expect windows 1\n"
    "expect best 8000 8100\n"
    "expect same 0\n"
    "expect nolock\n"
    "repeat 50\n" GAME_A "end\n"
    "expect same 1\n"
    "expect lock 8000 8100 ff00\n"
    "expect moves 1\n"
    "expect passes 0\n"
    "repeat 50\n" GAME_A "end\n"
    "expect passes 50\n"
    "expect moves 0\n"
    "expect lock 8000 8100 ff00\n" },

  { "the winner encloses the most loops",
    /* Two loops at the top level; the wider one encloses the other and
       wins even though it goes round less */
    "repeat 100\n"
    "  loop 8000 8100 ff00\n"
    "  loop 8040 8080 ff00 5\n"
    "  frame\n"
    "end\n"
    "expect best 8000 8100\n"
    "expect lock 8000 8100 ff00\n" },

  { "needs adjacent windows",
    "repeat 50\n" GAME_A "end\n"
    "frame 50\n"
    "expect none\n"
    "repeat 50\n" GAME_A "end\n"
    "expect same 0\n"
    "expect nolock\n"
    "repeat 50\n" GAME_A "end\n"
    "expect lock 8000 8100 ff00\n" },

  { "not a ROM loop",
    "repeat 150\n"
    "  loop 1000 1100 ff00 3\n"
    "  frame halt\n"
    "end\n"
    "expect best 1000 1100\n"
    "expect same 1\n"
    "expect nolock\n" },

  { "not with the stack in screen memory",
    "repeat 100\n"
    "  loop 8000 8100 5000 10\n"
    "  frame\n"
    "end\n"
    "expect none\n"
    "expect nolock\n" },

  { "not above the stack found from CALLs",
    /* A drawing routine pointing SP high up (8800, with CALLs at fefe) */
    "repeat 100\n"
    "  call fefe\n"
    "  loop 8000 8100 ff00\n"
    "  loop a000 a010 ff80 30\n"
    "  frame\n"
    "end\n"
    "expect best 8000 8100\n"
    "expect lock 8000 8100 ff00\n" },

  { "moves once the main loop has stopped",
    "repeat 100\n" GAME_A "end\n"
    "expect lock 8000 8100 ff00\n"
    "expect moves 1\n"
    "repeat 100\n" GAME_B "end\n"
    "expect lock 9000 9200 ff00\n"
    "expect moves 1\n" },

  { "stays while the main loop goes round",
    /* Another loop at the same level, not around the main loop, wins the
       windows (it encloses more), but the main loop keeps going */
    "repeat 100\n" GAME_A "end\n"
    "repeat 100\n"
    "  loop 9000 9200 ff00\n"
    "  loop 9010 9020 ff00\n"
    "  loop 9030 9040 ff00\n"
    "  loop 8000 8100 ff00\n"
    "  frame\n"
    "end\n"
    "expect best 9000 9200\n"
    "expect lock 8000 8100 ff00\n"
    "expect passes 100\n" },

  { "moves out to a loop around it",
    "repeat 100\n" GAME_A "end\n"
    "repeat 100\n"
    "  loop 7f00 8200 ff00\n"
    "  call fefe\n"
    "  loop 8000 8100 ff00\n"
    "  frame\n"
    "end\n"
    "expect best 7f00 8200\n"
    "expect lock 7f00 8200 ff00\n" },

  { "straight back to a known loop",
    "repeat 100\n" GAME_A "end\n"
    "repeat 100\n" GAME_B "end\n"
    "expect lock 9000 9200 ff00\n"
    "expect back 0\n"
    /* B stops; A is back. Not straight away: the lock has to have stopped
       going round for more than 10 frames */
    "frame 5\n"
    "loop 8000 8100 ff00\n"
    "expect back 0\n"
    "frame 6\n"
    "loop 8000 8100 ff00\n"
    "expect back 1\n"
    "expect lock 8000 8100 ff00\n"
    "loop 8000 8100 ff00\n"
    "expect passes 1\n" },

  { "held through a pause",
    "hold 1\n"
    "repeat 100\n" GAME_A "end\n"
    "expect lock 8000 8100 ff00\n"
    "expect moves 1\n"
    /* A room being drawn: the main loop stops, some other loop runs */
    "repeat 450\n" GAME_B "end\n"
    "expect lock 8000 8100 ff00\n"
    "expect moves 0\n"
    /* ...but not for ever: after 10 windows stopped it's let go */
    "repeat 100\n" GAME_B "end\n"
    "expect lock 9000 9200 ff00\n"
    "expect moves 1\n" },

  { "held, not straight back to a loop beside it",
    "repeat 100\n" GAME_B "end\n"
    "repeat 100\n" GAME_A "end\n"
    "expect lock 8000 8100 ff00\n"
    "hold 1\n"
    "frame 20\n"
    "loop 9000 9200 ff00\n"
    "expect back 0\n"
    "hold 0\n"
    "loop 9000 9200 ff00\n"
    "expect back 1\n" },
};

#define MAX_LINES 1024

struct run {
  const char *name;
  char *lines[ MAX_LINES ];
  int nlines;
  struct loop_detector detector;
  struct loop_detect_window window;
  int have_window, windows;
  libspectrum_dword frame;
  int passes, backs, moves;
  int failures, verbose;
};

static int
fail( struct run *r, int line, const char *what )
{
  fprintf( stderr, "%s: line %d: %s: %s\n", r->name, line + 1,
           r->lines[ line ], what );
  r->failures++;
  return 1;
}

static void
show_window( struct run *r )
{
  const struct loop_detect_window *w = &r->window;
  int c;

  printf( "  frame %lu: %d/%d halted, %d cands", (unsigned long)r->frame,
          w->halted, w->frames, w->ncand );
  for( c = 0; c < w->nbest; c++ )
    printf( " %04x-%04x x%lu (encloses %d)", w->best[ c ].to,
            w->best[ c ].from, (unsigned long)w->best[ c ].count,
            w->best[ c ].encloses );
  printf( " sp=%04x%s%s, %d passes\n", w->sp, w->same ? " same" : "",
          w->lock_moved ? " LOCK MOVED" : "", w->passes );
}

static void
event( struct run *r, loop_detect_event e )
{
  if( e == LOOP_DETECT_PASS ) r->passes++;
  if( e == LOOP_DETECT_BACK ) r->backs++;
}

static int
expect( struct run *r, int line, char **arg, int nargs )
{
  struct loop_detect_loop lock;
  int locked = loop_detect_locked( &r->detector, &lock );
  char msg[ 128 ];
  int want, *counter = NULL;

  if( nargs < 1 ) return fail( r, line, "what to expect?" );

  if( !strcmp( arg[0], "lock" ) && nargs == 4 ) {
    if( !locked ) return fail( r, line, "no lock" );
    if( lock.to != strtoul( arg[1], NULL, 16 ) ||
        lock.from != strtoul( arg[2], NULL, 16 ) ||
        lock.sp != strtoul( arg[3], NULL, 16 ) ) {
      snprintf( msg, sizeof( msg ), "locked on %04x %04x %04x", lock.to,
                lock.from, lock.sp );
      return fail( r, line, msg );
    }
    return 0;
  }
  if( !strcmp( arg[0], "nolock" ) && nargs == 1 ) {
    if( !locked ) return 0;
    snprintf( msg, sizeof( msg ), "locked on %04x %04x %04x", lock.to,
              lock.from, lock.sp );
    return fail( r, line, msg );
  }
  if( !r->have_window &&
      ( !strcmp( arg[0], "best" ) || !strcmp( arg[0], "none" ) ||
        !strcmp( arg[0], "same" ) ) )
    return fail( r, line, "no window has ended yet" );
  if( !strcmp( arg[0], "best" ) && nargs == 3 ) {
    if( !r->window.nbest ) return fail( r, line, "no candidates" );
    if( r->window.best[0].to == strtoul( arg[1], NULL, 16 ) &&
        r->window.best[0].from == strtoul( arg[2], NULL, 16 ) ) return 0;
    snprintf( msg, sizeof( msg ), "best is %04x %04x", r->window.best[0].to,
              r->window.best[0].from );
    return fail( r, line, msg );
  }
  if( !strcmp( arg[0], "none" ) && nargs == 1 ) {
    if( !r->window.nbest ) return 0;
    return fail( r, line, "there were candidates" );
  }
  if( !strcmp( arg[0], "same" ) && nargs == 2 ) {
    if( !r->window.same == !atoi( arg[1] ) ) return 0;
    return fail( r, line, r->window.same ? "same" : "not same" );
  }

  if( nargs != 2 ) return fail( r, line, "bad expect" );
  want = atoi( arg[1] );
  if( !strcmp( arg[0], "passes" ) ) counter = &r->passes;
  else if( !strcmp( arg[0], "back" ) ) counter = &r->backs;
  else if( !strcmp( arg[0], "moves" ) ) counter = &r->moves;
  else if( !strcmp( arg[0], "windows" ) ) {
    if( r->windows == want ) return 0;
    snprintf( msg, sizeof( msg ), "%d windows", r->windows );
    return fail( r, line, msg );
  } else {
    return fail( r, line, "bad expect" );
  }

  if( *counter == want ) { *counter = 0; return 0; }
  snprintf( msg, sizeof( msg ), "got %d", *counter );
  *counter = 0;
  return fail( r, line, msg );
}

/* Run lines [start, end); returns the line after, or -1 on a syntax error */
static int
run_lines( struct run *r, int start, int end )
{
  int line = start;

  while( line < end ) {
    char buffer[ 256 ], *arg[ 8 ], *p;
    int nargs = 0, n = 1;

    snprintf( buffer, sizeof( buffer ), "%s", r->lines[ line ] );
    if( ( p = strchr( buffer, '#' ) ) ) *p = '\0';
    for( p = strtok( buffer, " \t\r\n" ); p && nargs < 8;
         p = strtok( NULL, " \t\r\n" ) )
      arg[ nargs++ ] = p;

    if( !nargs ) { line++; continue; }

    if( !strcmp( arg[0], "repeat" ) && nargs == 2 ) {
      /* Find the matching end */
      int depth = 1, body = line + 1, stop = body, i;
      for( ; stop < end; stop++ ) {
        char word[ 16 ] = "";
        sscanf( r->lines[ stop ], " %15s", word );
        if( !strcmp( word, "repeat" ) ) depth++;
        if( !strcmp( word, "end" ) && !--depth ) break;
      }
      if( stop == end ) { fail( r, line, "no end" ); return -1; }
      for( i = atoi( arg[1] ); i > 0; i-- )
        if( run_lines( r, body, stop ) < 0 ) return -1;
      line = stop + 1;
      continue;
    }

    if( !strcmp( arg[0], "call" ) && nargs == 2 ) {
      loop_detect_call( &r->detector, strtoul( arg[1], NULL, 16 ) );
    } else if( !strcmp( arg[0], "loop" ) && ( nargs == 4 || nargs == 5 ) ) {
      libspectrum_word to = strtoul( arg[1], NULL, 16 );
      libspectrum_word from = strtoul( arg[2], NULL, 16 );
      libspectrum_word sp = strtoul( arg[3], NULL, 16 );
      if( nargs == 5 ) n = atoi( arg[4] );
      while( n-- > 0 )
        event( r, loop_detect_jump( &r->detector, from, to, sp, r->frame ) );
    } else if( !strcmp( arg[0], "frame" ) && nargs <= 3 ) {
      int halted = nargs > 1 && !strcmp( arg[1], "halt" );
      if( nargs > 1 + halted ) n = atoi( arg[ 1 + halted ] );
      while( n-- > 0 ) {
        if( loop_detect_frame_end( &r->detector, halted, r->frame,
                                   &r->window ) ) {
          r->have_window = 1;
          r->windows++;
          if( r->window.lock_moved ) r->moves++;
          if( r->verbose ) show_window( r );
        }
        r->frame++;
      }
    } else if( !strcmp( arg[0], "hold" ) && nargs == 2 ) {
      loop_detect_hold( &r->detector, atoi( arg[1] ) );
    } else if( !strcmp( arg[0], "expect" ) ) {
      expect( r, line, arg + 1, nargs - 1 );
    } else {
      fail( r, line, "don't understand" );
      return -1;
    }
    line++;
  }

  return line;
}

/* Run one trace; returns its number of failures */
static int
run_trace( const char *name, char *text, int verbose )
{
  static struct run r;
  char *p;

  memset( &r, 0, sizeof( r ) );
  r.name = name;
  r.verbose = verbose;
  loop_detect_reset( &r.detector );

  for( p = strtok( text, "\n" ); p; p = strtok( NULL, "\n" ) ) {
    if( r.nlines == MAX_LINES ) {
      fprintf( stderr, "%s: too many lines\n", name );
      return 1;
    }
    r.lines[ r.nlines++ ] = p;
  }
  if( verbose ) printf( "%s\n", name );
  run_lines( &r, 0, r.nlines );

  printf( "%s: %s\n", r.failures ? "FAIL" : "ok", name );
  return r.failures;
}

static char *
read_file( const char *name )
{
  FILE *f = fopen( name, "rb" );
  char *text;
  long length;

  if( !f ) { perror( name ); return NULL; }
  fseek( f, 0, SEEK_END ); length = ftell( f ); fseek( f, 0, SEEK_SET );
  text = malloc( length + 1 );
  if( !text || fread( text, 1, length, f ) != (size_t)length ) {
    fclose( f ); free( text ); return NULL;
  }
  text[ length ] = '\0';
  fclose( f );
  return text;
}

int
main( int argc, char **argv )
{
  int i, failures = 0, verbose = 0, files = 0;

  for( i = 1; i < argc; i++ ) {
    char *text;
    if( !strcmp( argv[i], "-v" ) ) { verbose = 1; continue; }
    files++;
    text = read_file( argv[i] );
    if( !text ) { failures++; continue; }
    failures += run_trace( argv[i], text, verbose );
    free( text );
  }

  if( !files )
    for( i = 0; i < (int)( sizeof( builtin ) / sizeof( builtin[0] ) ); i++ ) {
      char *text = strdup( builtin[i].trace );
      failures += run_trace( builtin[i].name, text, verbose );
      free( text );
    }

  return failures ? 1 : 0;
}
