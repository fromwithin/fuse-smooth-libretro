/* inputdetecttest.c: replay port reads through the joystick detector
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

/* usage: inputdetecttest [-v] [TRACE-FILE...]

   With no files, runs the traces built in below. -v prints each window's
   result as it ends.

   A trace is a made-up run of a game's port reads, a line each:

     code ADDR BYTE...      put these bytes in memory at ADDR
     read PORT PC [N]       the IN instruction ending at PC reads PORT, N
                            times (default 1)
     frame [N]              N frames end (default 1)
     fuller 0|1             input_detect_fuller()
     repeat N ... end       the lines between, N times (they may nest)
     expect choice T [T2]   the choice for joystick 1 (and 2, default none)
     expect says T [T2]     what the last window said
     expect changes N       choice changes since the last check
     expect windows N       windows ended so far
     expect bits PC MASK    input_detect_bits() for the IN ending at PC
     # ...                  a comment

   Addresses, ports, bytes and masks are hex, counts decimal. Types are
   none, cursor, kempston, sinclair1, sinclair2 and fuller. Memory starts
   as zeros (NOPs). */

#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "input_detect.h"

/* Code for the traces: each is an IN followed by the code that tests what
   it read; the address after the IN is the one to read with */
#define CODE \
  /* 8002: BIT 4,A; JR Z: key 5, the Cursor joystick's left */ \
  "code 8000 db fe cb 67 28 02 c9\n" \
  /* 8012: RRA and JR NC for bits 0, 2, 3 and 4: Cursor's 0 8 7 6 */ \
  "code 8010 db fe 1f 30 0a 1f 1f 30 07 1f 30 04 1f 30 01 c9\n" \
  /* 8022: IN A,(C); BIT 1,A; BIT 0,A: Sinclair 1's 9 (up) and 0 */ \
  "code 8020 ed 78 cb 4f 28 02 cb 47 c9\n" \
  /* 8032: CPL; AND 1F; LD (9000),A: all the keys, tested later */ \
  "code 8030 db fe 2f e6 1f 32 00 90 c9\n" \
  /* 8042: IN E,(C); BIT 3,E */ \
  "code 8040 ed 58 cb 5b c9\n" \
  /* 8052: AND 10; JR Z */ \
  "code 8050 db fe e6 10 28 02 c9\n" \
  /* 8062: LD B,A; BIT 1,B */ \
  "code 8060 db fe 47 cb 48 c9\n" \
  /* 8072: LD B,5; loop: RRA; JR NC; DJNZ loop: all the keys */ \
  "code 8070 db fe 06 05 1f 30 04 10 fb c9\n" \
  /* 8082: RLA x3; JR C: bit 5 */ \
  "code 8080 db fe 17 17 17 38 02 c9\n" \
  /* 8092: OR E0; INC A; JR Z: any key */ \
  "code 8090 db fe f6 e0 3c 28 02 c9\n" \
  /* 80a2: INI */ \
  "code 80a0 ed a2 c9\n" \
  /* 80b2: JR over two bytes; BIT 2,A */ \
  "code 80b0 db fe 18 02 00 00 cb 57 c9\n" \
  /* 80c2: AND (HL): a mask from memory */ \
  "code 80c0 db fe a6 c9\n" \
  /* 80d2: RRA; BIT 0,A: bit 1 */ \
  "code 80d0 db fe 1f cb 47 c9\n" \
  /* 80e2: EX DE,HL with the value in E, then BIT 4,L */ \
  "code 80e0 db fe 5f eb cb 65 c9\n"

/* All eight half-rows, read with code that tests them all */
#define ALL_ROWS \
  "read fefe 8032\n" "read fdfe 8032\n" "read fbfe 8032\n" \
  "read f7fe 8032\n" "read effe 8032\n" "read dffe 8032\n" \
  "read bffe 8032\n" "read 7ffe 8032\n"

static const struct { const char *name, *trace; } builtin[] = {

  { "what code tests",
    CODE
    "expect bits 8002 10\n"
    "expect bits 8012 1d\n"
    "expect bits 8022 03\n"
    "expect bits 8032 00\n"
    "expect bits 8042 08\n"
    "expect bits 8052 10\n"
    "expect bits 8062 02\n"
    "expect bits 8072 00\n"
    "expect bits 8082 20\n"
    "expect bits 8092 00\n"
    "expect bits 80a2 00\n"
    "expect bits 80b2 04\n"
    "expect bits 80c2 00\n"
    "expect bits 80d2 02\n"
    "expect bits 80e2 10\n" },

  { "kempston after two windows",
    "repeat 50\n"
    "  read 001f 9000\n"
    "  read 7ffe 8032\n"            /* and space, to pause */
    "  frame\n"
    "end\n"
    "expect windows 1\n"
    "expect says kempston\n"
    "expect choice none\n"
    "repeat 50\n"
    "  read 001f 9000\n"
    "  frame\n"
    "end\n"
    "expect choice kempston\n"
    "expect changes 1\n" },

  { "a probe at startup isn't steady",
    "repeat 5\n"
    "  read 001f 9000\n"
    "  frame\n"
    "end\n"
    "frame 195\n"
    "expect choice none\n" },

  { "steady is ten frames a window",
    "repeat 20\n"
    "  read 001f 9000\n"
    "  frame 5\n"
    "end\n"
    "expect choice kempston\n" },

  { "less than ten isn't",
    "repeat 18\n"
    "  read 001f 9000\n"
    "  frame 6\n"
    "end\n"
    "expect choice none\n" },

  { "the menu reads everything, then the game Sinclair 1",
    CODE
    "repeat 100\n"
    "  read 001f 9000\n"
    "  " ALL_ROWS
    "  frame\n"
    "end\n"
    "expect choice kempston\n"
    "repeat 100\n"
    "  read effe 8022\n"
    "  read 7ffe 8032\n"
    "  frame\n"
    "end\n"
    "expect choice sinclair1\n"
    "expect changes 2\n" },

  { "cursor",
    CODE
    "repeat 100\n"
    "  read f7fe 8002\n"
    "  read effe 8012\n"
    "  frame\n"
    "end\n"
    "expect choice cursor\n" },

  { "cursor, with the value in another register",
    CODE
    "repeat 100\n"
    "  read f7fe 80e2\n"
    "  read effe 8042\n"
    "  frame\n"
    "end\n"
    "expect choice cursor\n" },

  { "two players on Interface 2",
    CODE
    "repeat 100\n"
    "  read effe 8022\n"
    "  read f7fe 8032\n"
    "  frame\n"
    "end\n"
    "expect choice sinclair1 sinclair2\n" },

  { "sinclair 1 read for later",
    CODE
    "repeat 100\n"
    "  read effe 8032\n"
    "  frame\n"
    "end\n"
    "expect choice sinclair1\n" },

  { "sinclair 2 alone",
    CODE
    "repeat 100\n"
    "  read f7fe 8072\n"
    "  frame\n"
    "end\n"
    "expect choice sinclair2\n" },

  { "both half-rows read for later: can't tell",
    CODE
    "repeat 100\n"
    "  read effe 8032\n"
    "  read f7fe 8032\n"
    "  frame\n"
    "end\n"
    "expect says none\n"
    "expect choice none\n" },

  { "6-0 tested without 9 isn't Sinclair",
    CODE
    "repeat 100\n"
    "  read effe 8012\n"
    "  frame\n"
    "end\n"
    "expect choice none\n" },

  { "a keyboard scan says nothing",
    CODE
    "repeat 100\n"
    "  " ALL_ROWS
    "  frame\n"
    "end\n"
    "expect says none\n"
    "expect choice none\n" },

  { "fuller only with the box",
    "repeat 100\n"
    "  read 007f 9000\n"
    "  frame\n"
    "end\n"
    "expect choice none\n"
    "fuller 1\n"
    "repeat 100\n"
    "  read 007f 9000\n"
    "  frame\n"
    "end\n"
    "expect choice fuller\n" },

  { "a window that can't tell keeps the choice",
    "repeat 100\n"
    "  read 001f 9000\n"
    "  frame\n"
    "end\n"
    "frame 200\n"
    "expect choice kempston\n"
    "expect changes 1\n" },

  { "windows must agree in a row",
    CODE
    "repeat 50\n"
    "  read 001f 9000\n"
    "  frame\n"
    "end\n"
    "repeat 50\n"
    "  read effe 8022\n"
    "  frame\n"
    "end\n"
    "repeat 50\n"
    "  read 001f 9000\n"
    "  frame\n"
    "end\n"
    "expect windows 3\n"
    "expect choice none\n" },

  { "mouse and other ports aren't joysticks",
    "repeat 100\n"
    "  read fadf 9000\n"
    "  read ffdf 9000\n"
    "  read fffd 9000\n"
    "  read 00ff 9000\n"
    "  frame\n"
    "end\n"
    "expect choice none\n" },
};

#define MAX_LINES 1024
#define MAX_ARGS 32

static libspectrum_byte memory[ 0x10000 ];

static libspectrum_byte
peek( libspectrum_word address )
{
  return memory[ address ];
}

struct run {
  const char *name;
  char *lines[ MAX_LINES ];
  int nlines;
  struct input_detector detector;
  struct input_detect_window window;
  int have_window, windows, changes;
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
  const struct input_detect_window *w = &r->window;
  int i;

  printf( "  window %d: rows", r->windows );
  for( i = 0; i < 8; i++ ) printf( " %d", w->seen[ i ] );
  printf( ", bits f7=%02x ef=%02x, kempston %d, fuller %d: %s/%s%s\n",
          w->row_bits[ INPUT_DETECT_ROW_15 ], w->row_bits[ INPUT_DETECT_ROW_60 ],
          w->seen[ 8 ], w->seen[ 9 ], input_detect_name( w->says[ 0 ] ),
          input_detect_name( w->says[ 1 ] ), w->changed ? " CHANGED" : "" );
}

static int
type( const char *name, input_detect_type *t )
{
  static const struct { const char *name; input_detect_type t; } types[] = {
    { "none", INPUT_DETECT_NONE }, { "cursor", INPUT_DETECT_CURSOR },
    { "kempston", INPUT_DETECT_KEMPSTON },
    { "sinclair1", INPUT_DETECT_SINCLAIR1 },
    { "sinclair2", INPUT_DETECT_SINCLAIR2 },
    { "fuller", INPUT_DETECT_FULLER },
  };
  size_t i;

  for( i = 0; i < sizeof( types ) / sizeof( types[0] ); i++ )
    if( !strcmp( name, types[i].name ) ) { *t = types[i].t; return 0; }
  return 1;
}

static int
expect_types( struct run *r, int line, char **arg, int nargs,
              input_detect_type got1, input_detect_type got2 )
{
  input_detect_type want1, want2 = INPUT_DETECT_NONE;
  char msg[ 128 ];

  if( nargs < 2 || nargs > 3 || type( arg[1], &want1 ) ||
      ( nargs == 3 && type( arg[2], &want2 ) ) )
    return fail( r, line, "bad expect" );
  if( got1 == want1 && got2 == want2 ) return 0;
  snprintf( msg, sizeof( msg ), "got %s/%s", input_detect_name( got1 ),
            input_detect_name( got2 ) );
  return fail( r, line, msg );
}

static int
expect( struct run *r, int line, char **arg, int nargs )
{
  char msg[ 128 ];
  int want;

  if( nargs < 1 ) return fail( r, line, "what to expect?" );

  if( !strcmp( arg[0], "choice" ) )
    return expect_types( r, line, arg, nargs,
                         input_detect_choice( &r->detector, 0 ),
                         input_detect_choice( &r->detector, 1 ) );
  if( !strcmp( arg[0], "says" ) ) {
    if( !r->have_window ) return fail( r, line, "no window has ended yet" );
    return expect_types( r, line, arg, nargs, r->window.says[ 0 ],
                         r->window.says[ 1 ] );
  }
  if( !strcmp( arg[0], "bits" ) && nargs == 3 ) {
    libspectrum_byte got = input_detect_bits( strtoul( arg[1], NULL, 16 ),
                                              peek );
    if( got == strtoul( arg[2], NULL, 16 ) ) return 0;
    snprintf( msg, sizeof( msg ), "got %02x", got );
    return fail( r, line, msg );
  }

  if( nargs != 2 ) return fail( r, line, "bad expect" );
  want = atoi( arg[1] );
  if( !strcmp( arg[0], "windows" ) ) {
    if( r->windows == want ) return 0;
    snprintf( msg, sizeof( msg ), "%d windows", r->windows );
    return fail( r, line, msg );
  }
  if( !strcmp( arg[0], "changes" ) ) {
    int got = r->changes;
    r->changes = 0;
    if( got == want ) return 0;
    snprintf( msg, sizeof( msg ), "got %d", got );
    return fail( r, line, msg );
  }

  return fail( r, line, "bad expect" );
}

/* Run lines [start, end); returns the line after, or -1 on a syntax error */
static int
run_lines( struct run *r, int start, int end )
{
  int line = start;

  while( line < end ) {
    char buffer[ 256 ], *arg[ MAX_ARGS ], *p;
    int nargs = 0, n = 1, i;

    snprintf( buffer, sizeof( buffer ), "%s", r->lines[ line ] );
    if( ( p = strchr( buffer, '#' ) ) ) *p = '\0';
    for( p = strtok( buffer, " \t\r\n" ); p && nargs < MAX_ARGS;
         p = strtok( NULL, " \t\r\n" ) )
      arg[ nargs++ ] = p;

    if( !nargs ) { line++; continue; }

    if( !strcmp( arg[0], "repeat" ) && nargs == 2 ) {
      /* Find the matching end */
      int depth = 1, body = line + 1, stop = body;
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

    if( !strcmp( arg[0], "code" ) && nargs >= 3 ) {
      libspectrum_word address = strtoul( arg[1], NULL, 16 );
      for( i = 2; i < nargs; i++ )
        memory[ (libspectrum_word)( address + i - 2 ) ] =
          strtoul( arg[i], NULL, 16 );
    } else if( !strcmp( arg[0], "read" ) && ( nargs == 3 || nargs == 4 ) ) {
      libspectrum_word port = strtoul( arg[1], NULL, 16 );
      libspectrum_word pc = strtoul( arg[2], NULL, 16 );
      if( nargs == 4 ) n = atoi( arg[3] );
      while( n-- > 0 ) input_detect_read( &r->detector, port, pc, peek );
    } else if( !strcmp( arg[0], "frame" ) && nargs <= 2 ) {
      if( nargs > 1 ) n = atoi( arg[1] );
      while( n-- > 0 ) {
        if( input_detect_frame_end( &r->detector, &r->window ) ) {
          r->have_window = 1;
          r->windows++;
          if( r->window.changed ) r->changes++;
          if( r->verbose ) show_window( r );
        }
      }
    } else if( !strcmp( arg[0], "fuller" ) && nargs == 2 ) {
      input_detect_fuller( &r->detector, atoi( arg[1] ) );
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
  memset( memory, 0, sizeof( memory ) );
  r.name = name;
  r.verbose = verbose;
  input_detect_reset( &r.detector );
  input_detect_fuller( &r.detector, 0 );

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
