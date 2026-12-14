/* input_detect.c: working out which joystick a game is reading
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

/* How it works is described at the top of input_detect.h */

#include "config.h"

#include <string.h>

#include "input_detect.h"

/* The five key bits of a half-row */
#define KEY_BITS 0x1f

/* In half-row 0xeffe, key 9: Sinclair 1's up, which the Cursor joystick
   doesn't use */
#define ROW_60_KEY_9 0x02

/* In half-row 0xf7fe, keys 1-4: Sinclair 2's directions. The Cursor
   joystick uses only key 5 there */
#define ROW_15_KEYS_1_4 0x0f

/* Instructions looked at after an IN, at most */
#define BITS_MAX_STEPS 24

void
input_detect_reset( struct input_detector *d )
{
  int fuller = d->fuller;

  memset( d, 0, sizeof( *d ) );
  d->fuller = fuller;
}

void
input_detect_fuller( struct input_detector *d, int present )
{
  d->fuller = present;
}

/* Looking at the code after an IN.

   The registers holding the value read (or something made from it) are
   followed through the instructions after the IN, for each a note of how
   its bits have moved (shifted right by sh) and which of the original bits
   are still in it (live), until the value is lost or the code goes
   somewhere that can't be followed (a CALL, a RET, a backward jump...).

   Only tests that pick out single bits count: BIT, AND with a mask of
   fewer than all five key bits, and a carry test after a shift. A test of
   all the keys at once (AND 0x1f, CP, OR A, INC A...) is what any game
   reading the keys does, and says nothing about which ones it uses */

struct follow {
  int holds;                          /* registers holding the value */
  int sh[ 8 ];
  libspectrum_byte live[ 8 ];
  libspectrum_byte tested;            /* original bits tested */
  int carry;                          /* original bit in the carry flag, or
                                         -1 */
  libspectrum_word start;             /* the address after the IN */
  int generic;                        /* jumped back into the code after the
                                         IN: a loop over the bits, which is
                                         how a game reads any keys */
};

/* Register numbers as in the opcodes: B C D E H L (HL) A */
#define REG_A 7
#define HOLDS( f, r ) ( ( f )->holds & ( 1 << ( r ) ) )

/* The original bits that bits <mask> of register r came from */
static libspectrum_byte
original( const struct follow *f, int r, libspectrum_byte mask )
{
  libspectrum_byte bits = 0;
  int i, o;

  for( i = 0; i < 8; i++ ) {
    if( !( mask & ( 1 << i ) ) ) continue;
    o = i + f->sh[ r ];
    if( o >= 0 && o < 8 ) bits |= 1 << o;
  }

  return bits & f->live[ r ];
}

static void
drop( struct follow *f, int r )
{
  if( r != 6 ) f->holds &= ~( 1 << r );
}

static void
copy( struct follow *f, int to, int from )
{
  if( to == 6 ) return;
  if( from == 6 || !HOLDS( f, from ) ) { drop( f, to ); return; }

  f->holds |= 1 << to;
  f->sh[ to ] = f->sh[ from ];
  f->live[ to ] = f->live[ from ];
}

/* A shift or rotate of register r: what goes into the carry is noted, and
   counts as tested if a carry test follows */
static void
shift( struct follow *f, int r, int right )
{
  int o;

  if( r == 6 || !HOLDS( f, r ) ) return;

  o = right ? f->sh[ r ] : 7 + f->sh[ r ];
  if( o >= 0 && o < 8 && ( f->live[ r ] & ( 1 << o ) ) ) f->carry = o;
  f->sh[ r ] += right ? 1 : -1;
}

static void
carry_test( struct follow *f, int carry )
{
  if( carry >= 0 ) f->tested |= 1 << carry;
}

static void
swap( struct follow *f, int a, int b )
{
  int ha = HOLDS( f, a ) ? 1 : 0, hb = HOLDS( f, b ) ? 1 : 0;
  int sh = f->sh[ a ];
  libspectrum_byte live = f->live[ a ];

  f->sh[ a ] = f->sh[ b ]; f->live[ a ] = f->live[ b ];
  f->sh[ b ] = sh; f->live[ b ] = live;
  f->holds &= ~( ( 1 << a ) | ( 1 << b ) );
  f->holds |= ( hb << a ) | ( ha << b );
}

/* An 8-bit ALU operation on A: group g (ADD ADC SUB SBC AND XOR OR CP),
   with register s, or n if s is -1 */
static void
alu( struct follow *f, int g, int s, libspectrum_byte n )
{
  libspectrum_byte bits;

  if( !HOLDS( f, REG_A ) ) return;

  if( s == REG_A ) {
    /* AND A, OR A, CP A only set the flags; ADD A,A and ADC A,A shift
       left; XOR A and SUB A clear it */
    if( g == 0 || g == 1 ) shift( f, REG_A, 0 );
    else if( g == 2 || g == 3 || g == 5 ) drop( f, REG_A );
    return;
  }

  if( s >= 0 ) {
    /* With a register or memory: a mask we can't know (redefinable keys,
       say), or arithmetic */
    if( g != 5 && g != 6 && g != 7 ) drop( f, REG_A );
    return;
  }

  switch( g ) {
  case 4:                               /* AND n */
    bits = original( f, REG_A, n );
    if( ( bits & KEY_BITS ) != ( f->live[ REG_A ] & KEY_BITS ) )
      f->tested |= bits;
    f->live[ REG_A ] = bits;
    break;
  case 6:                               /* OR n: those bits are set now */
    f->live[ REG_A ] &= ~original( f, REG_A, n );
    break;
  case 5: case 7:                       /* XOR n, CP n */
    break;
  default:                              /* arithmetic */
    drop( f, REG_A );
    break;
  }
}

/* A conditional jump to <to>: back into the code after the IN is a loop
   (see generic, above). Returns non-zero to stop */
static int
jump_back( struct follow *f, libspectrum_word addr, int to )
{
  if( to >= f->start && to <= addr ) f->generic = 1;
  return f->generic;
}

/* Called with the opcode at <addr>; returns the address of the next one
   to look at, or -1 to stop */
static int
step( struct follow *f, libspectrum_word addr, input_detect_peek_fn peek )
{
  libspectrum_byte op = peek( addr ), x;
  int carry = f->carry, r, g;
  signed char e;

  f->carry = -1;

  /* LD r,r' (0x76 is HALT) */
  if( op >= 0x40 && op < 0x80 ) {
    if( op == 0x76 ) return -1;
    copy( f, ( op >> 3 ) & 7, op & 7 );
    f->carry = carry;
    return addr + 1;
  }

  /* ALU A,r */
  if( op >= 0x80 && op < 0xc0 ) {
    alu( f, ( op >> 3 ) & 7, op & 7, 0 );
    return addr + 1;
  }

  switch( op & 0xc7 ) {
  case 0x04: case 0x05:                 /* INC r, DEC r */
    drop( f, ( op >> 3 ) & 7 );
    return addr + 1;
  case 0x06:                            /* LD r,n */
    drop( f, ( op >> 3 ) & 7 );
    f->carry = carry;
    return addr + 2;
  case 0xc6:                            /* ALU A,n */
    alu( f, ( op >> 3 ) & 7, -1, peek( addr + 1 ) );
    return addr + 2;
  case 0xc0:                            /* RET cc */
    if( op == 0xd0 || op == 0xd8 ) carry_test( f, carry );
    return addr + 1;
  case 0xc2:                            /* JP cc,nn */
    if( op == 0xd2 || op == 0xda ) carry_test( f, carry );
    if( jump_back( f, addr, peek( addr + 1 ) | ( peek( addr + 2 ) << 8 ) ) )
      return -1;
    return addr + 3;
  case 0xc4: case 0xc7:                 /* CALL cc,nn; RST */
    return -1;
  }

  switch( op & 0xcf ) {
  case 0x01:                            /* LD rr,nn */
  case 0x03: case 0x0b:                 /* INC rr, DEC rr */
    if( ( op >> 4 ) < 3 ) {
      drop( f, ( op >> 4 ) * 2 ); drop( f, ( op >> 4 ) * 2 + 1 );
    }
    return addr + ( ( op & 0x0f ) == 0x01 ? 3 : 1 );
  case 0x09:                            /* ADD HL,rr */
    drop( f, 4 ); drop( f, 5 );
    return addr + 1;
  case 0xc1:                            /* POP rr */
    if( op == 0xf1 ) drop( f, REG_A );
    else { drop( f, ( ( op >> 4 ) & 3 ) * 2 );
           drop( f, ( ( op >> 4 ) & 3 ) * 2 + 1 ); }
    return addr + 1;
  case 0xc5:                            /* PUSH rr */
    f->carry = carry;
    return addr + 1;
  }

  switch( op ) {

  case 0x00: case 0xf3: case 0xfb:      /* NOP, DI, EI */
  case 0x2f:                            /* CPL: the bits stay put */
  case 0x02: case 0x12:                 /* LD (BC),A; LD (DE),A */
  case 0xf9:                            /* LD SP,HL */
    f->carry = carry;
    return addr + 1;
  case 0x32: case 0x22:                 /* LD (nn),A; LD (nn),HL */
    f->carry = carry;
    return addr + 3;
  case 0xd3:                            /* OUT (n),A */
    return addr + 2;

  case 0x0a: case 0x1a:                 /* LD A,(BC); LD A,(DE) */
  case 0x08: case 0x27:                 /* EX AF,AF'; DAA */
    drop( f, REG_A );
    return addr + 1;
  case 0x3a:                            /* LD A,(nn) */
    drop( f, REG_A );
    return addr + 3;
  case 0xdb:                            /* IN A,(n) */
    drop( f, REG_A );
    return addr + 2;
  case 0x2a:                            /* LD HL,(nn) */
    drop( f, 4 ); drop( f, 5 );
    return addr + 3;
  case 0xe3:                            /* EX (SP),HL */
    drop( f, 4 ); drop( f, 5 );
    return addr + 1;
  case 0xeb:                            /* EX DE,HL */
    swap( f, 2, 4 ); swap( f, 3, 5 );
    return addr + 1;

  case 0x37: case 0x3f:                 /* SCF, CCF */
    return addr + 1;

  case 0x07: case 0x17:                 /* RLCA, RLA */
    shift( f, REG_A, 0 );
    return addr + 1;
  case 0x0f: case 0x1f:                 /* RRCA, RRA */
    shift( f, REG_A, 1 );
    return addr + 1;

  case 0x10:                            /* DJNZ: on through */
  case 0x20: case 0x28:                 /* JR NZ, JR Z */
  case 0x30: case 0x38:                 /* JR NC, JR C */
    if( op == 0x10 ) drop( f, 0 );
    else if( op >= 0x30 ) carry_test( f, carry );
    else f->carry = carry;
    e = (signed char)peek( addr + 1 );
    if( jump_back( f, addr, addr + 2 + e ) ) return -1;
    return addr + 2;
  case 0x18:                            /* JR: forward only */
    e = (signed char)peek( addr + 1 );
    if( e < 0 ) return -1;
    f->carry = carry;
    return (libspectrum_word)( addr + 2 + e );
  case 0xc3:                            /* JP nn: forward only */
    x = peek( addr + 1 );
    r = x | ( peek( addr + 2 ) << 8 );
    if( r <= addr ) return -1;
    f->carry = carry;
    return r;

  case 0xcb:
    x = peek( addr + 1 );
    r = x & 7;
    g = x >> 6;
    if( r != 6 && HOLDS( f, r ) ) {
      if( g == 0 ) {
        /* RLC RRC RL RR SLA SRA SLL SRL: the odd ones go right */
        shift( f, r, ( x >> 3 ) & 1 );
      } else if( g == 1 ) {
        f->tested |= original( f, r, 1 << ( ( x >> 3 ) & 7 ) );
        f->carry = carry;
      } else {
        f->live[ r ] &= ~original( f, r, 1 << ( ( x >> 3 ) & 7 ) );
      }
    }
    return addr + 2;

  case 0xed:
    x = peek( addr + 1 );
    if( ( x & 0xc7 ) == 0x40 ) {        /* IN r,(C) */
      drop( f, ( x >> 3 ) & 7 );
      return addr + 2;
    }
    if( ( x & 0xc7 ) == 0x41 ) return addr + 2;  /* OUT (C),r */
    return -1;

  case 0xdd: case 0xfd:
    x = peek( addr + 1 );
    if( x == 0x76 ) return -1;
    if( ( x & 0xc7 ) == 0x46 ) {        /* LD r,(IX+d) */
      drop( f, ( x >> 3 ) & 7 );
      return addr + 3;
    }
    if( ( x & 0xf8 ) == 0x70 ) {        /* LD (IX+d),r */
      f->carry = carry;
      return addr + 3;
    }
    if( ( x & 0xc7 ) == 0x86 ) {        /* ALU A,(IX+d) */
      alu( f, ( x >> 3 ) & 7, 6, 0 );
      return addr + 3;
    }
    switch( x ) {
    case 0x21: case 0x36: return addr + 4;       /* LD IX,nn; LD (IX+d),n */
    case 0x23: case 0x2b: case 0xe5: case 0xe1: return addr + 2;
    case 0xcb: return addr + 4;
    }
    return -1;
  }

  return -1;
}

libspectrum_byte
input_detect_bits( libspectrum_word pc, input_detect_peek_fn peek )
{
  struct follow f;
  libspectrum_byte op = peek( pc - 2 ), x = peek( pc - 1 );
  int r, i, addr;

  /* Which instruction did the reading, and into which register */
  if( op == 0xed && ( x & 0xc7 ) == 0x40 ) {
    r = ( x >> 3 ) & 7;
    if( r == 6 ) return 0;              /* IN F,(C): only the flags */
  } else if( op == 0xdb ) {
    r = REG_A;
  } else {
    return 0;                           /* INI, INIR and so on */
  }

  memset( &f, 0, sizeof( f ) );
  f.holds = 1 << r;
  f.live[ r ] = 0xff;
  f.carry = -1;
  f.start = pc;

  addr = pc;
  for( i = 0; i < BITS_MAX_STEPS && f.holds && addr >= 0; i++ )
    addr = step( &f, addr, peek );

  return f.generic ? 0 : f.tested;
}

static libspectrum_byte
bits_cached( struct input_detector *d, libspectrum_word pc,
             input_detect_peek_fn peek )
{
  int i = ( pc ^ ( pc >> 4 ) ) & ( INPUT_DETECT_CACHE_SIZE - 1 );

  if( !d->cache[ i ].used || d->cache[ i ].pc != pc ) {
    d->cache[ i ].used = 1;
    d->cache[ i ].pc = pc;
    d->cache[ i ].bits = input_detect_bits( pc, peek );
  }

  return d->cache[ i ].bits;
}

void
input_detect_read( struct input_detector *d, libspectrum_word port,
                   libspectrum_word pc, input_detect_peek_fn peek )
{
  libspectrum_byte high = port >> 8, rows = ~high;
  int row;

  if( !( port & 0x0001 ) ) {

    /* The keyboard: only reads of a single half-row tell us anything */
    if( !rows || ( rows & ( rows - 1 ) ) ) return;
    for( row = 0; !( rows & ( 1 << row ) ); row++ ) ;

    d->frame_sources |= INPUT_DETECT_SOURCE_ROW( row );
    if( peek && ( row == INPUT_DETECT_ROW_15 || row == INPUT_DETECT_ROW_60 ) )
      d->row_bits[ row ] |= bits_cached( d, pc, peek );

  } else if( ( port & 0x00ff ) == 0x7f ) {
    if( d->fuller ) d->frame_sources |= INPUT_DETECT_SOURCE_FULLER;
  } else if( !( port & 0x00e0 ) ) {
    d->frame_sources |= INPUT_DETECT_SOURCE_KEMPSTON;
  }
}

/* What a window's reads say, for joysticks 1 and 2 */
static void
judge( const struct input_detector *d, input_detect_type says[ 2 ] )
{
  int steady[ INPUT_DETECT_SOURCES ];
  int i, rows = 0, e, f;
  libspectrum_byte eb = d->row_bits[ INPUT_DETECT_ROW_60 ] & KEY_BITS;
  libspectrum_byte fb = d->row_bits[ INPUT_DETECT_ROW_15 ] & KEY_BITS;

  says[ 0 ] = says[ 1 ] = INPUT_DETECT_NONE;

  for( i = 0; i < INPUT_DETECT_SOURCES; i++ ) {
    steady[ i ] = d->seen[ i ] >= INPUT_DETECT_STEADY_FRAMES;
    if( i < 8 && steady[ i ] ) rows++;
  }
  e = steady[ INPUT_DETECT_ROW_60 ];
  f = steady[ INPUT_DETECT_ROW_15 ];

  /* A game that reads a Kempston or Fuller joystick steadily is using it,
     even if it reads the keys too (for pause and so on) */
  if( steady[ 8 ] ) { says[ 0 ] = INPUT_DETECT_KEMPSTON; return; }
  if( steady[ 9 ] ) { says[ 0 ] = INPUT_DETECT_FULLER; return; }

  /* Scanning the whole keyboard: the half-rows say nothing */
  if( rows >= INPUT_DETECT_SCAN_ROWS ) return;

  if( e && f ) {
    if( eb & ROW_60_KEY_9 ) {
      /* Sinclair 1, and 1-5 is player 2's Sinclair 2 */
      says[ 0 ] = INPUT_DETECT_SINCLAIR1;
      says[ 1 ] = INPUT_DETECT_SINCLAIR2;
    } else if( fb & ROW_15_KEYS_1_4 ) {
      if( eb ) {
        says[ 0 ] = INPUT_DETECT_SINCLAIR2;  /* 6-0 without 9: other keys */
      } else {
        says[ 0 ] = INPUT_DETECT_SINCLAIR1;
        says[ 1 ] = INPUT_DETECT_SINCLAIR2;
      }
    } else if( eb || fb ) {
      /* Single keys tested, but never 9 or 1-4 */
      says[ 0 ] = INPUT_DETECT_CURSOR;
    }
    return;
  }

  /* One half-row alone: Sinclair, unless the game tests single keys in it
     and never one that Sinclair needs */
  if( e && ( !eb || ( eb & ROW_60_KEY_9 ) ) )
    says[ 0 ] = INPUT_DETECT_SINCLAIR1;
  else if( f && ( !fb || ( fb & ROW_15_KEYS_1_4 ) ) )
    says[ 0 ] = INPUT_DETECT_SINCLAIR2;
}

int
input_detect_frame_end( struct input_detector *d,
                        struct input_detect_window *window )
{
  input_detect_type says[ 2 ];
  int i, changed = 0;

  for( i = 0; i < INPUT_DETECT_SOURCES; i++ )
    if( d->frame_sources & ( 1 << i ) ) d->seen[ i ]++;
  d->frame_sources = 0;

  if( ++d->frames < INPUT_DETECT_WINDOW_FRAMES ) return 0;

  judge( d, says );

  if( says[ 0 ] == INPUT_DETECT_NONE ) {
    d->agree = 0;
  } else {
    if( d->agree && says[ 0 ] == d->says[ 0 ] && says[ 1 ] == d->says[ 1 ] )
      d->agree++;
    else
      d->agree = 1;
    if( d->agree >= INPUT_DETECT_AGREE_WINDOWS &&
        ( says[ 0 ] != d->choice[ 0 ] || says[ 1 ] != d->choice[ 1 ] ) ) {
      d->choice[ 0 ] = says[ 0 ];
      d->choice[ 1 ] = says[ 1 ];
      changed = 1;
    }
  }
  d->says[ 0 ] = says[ 0 ];
  d->says[ 1 ] = says[ 1 ];

  if( window ) {
    window->frames = d->frames;
    memcpy( window->seen, d->seen, sizeof( window->seen ) );
    memcpy( window->row_bits, d->row_bits, sizeof( window->row_bits ) );
    window->says[ 0 ] = says[ 0 ];
    window->says[ 1 ] = says[ 1 ];
    window->changed = changed;
  }

  /* A new window: code may have changed, so the cache goes too */
  d->frames = 0;
  memset( d->seen, 0, sizeof( d->seen ) );
  memset( d->row_bits, 0, sizeof( d->row_bits ) );
  memset( d->cache, 0, sizeof( d->cache ) );

  return 1;
}

input_detect_type
input_detect_choice( const struct input_detector *d, int which )
{
  return which == 0 || which == 1 ? d->choice[ which ] : INPUT_DETECT_NONE;
}

const char *
input_detect_name( input_detect_type type )
{
  switch( type ) {
  case INPUT_DETECT_CURSOR: return "Cursor";
  case INPUT_DETECT_KEMPSTON: return "Kempston";
  case INPUT_DETECT_SINCLAIR1: return "Sinclair 1";
  case INPUT_DETECT_SINCLAIR2: return "Sinclair 2";
  case INPUT_DETECT_FULLER: return "Fuller";
  default: return "none";
  }
}
