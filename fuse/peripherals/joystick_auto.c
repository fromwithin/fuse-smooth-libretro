/* joystick_auto.c: joysticks set to auto take the type the game reads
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

#include "config.h"

#include <stdio.h>
#include <stdlib.h>

#include "libspectrum.h"

#include "debugger/debugger.h"
#include "input_detect.h"
#include "joystick.h"
#include "joystick_auto.h"
#include "memory_pages.h"
#include "module.h"
#include "periph.h"
#include "peripherals/disk/beta.h"
#include "rzx.h"
#include "settings.h"
#include "spectrum.h"
#include "tape.h"
#include "z80/z80.h"

int joystick_auto_active = 0;
int joystick_auto_changed = 0;

static int on[ JOYSTICK_KEYBOARD + 1 ];
static struct input_detector detector;

/* FUSE_INPUT_TRACE: a log of each window, for bug reports */
static FILE *trace;
static int trace_checked;

static void joystick_auto_reset( int hard_reset );

static module_info_t joystick_auto_module_info = {

  /* .reset = */ joystick_auto_reset,
  /* .romcs = */ NULL,
  /* .snapshot_enabled = */ NULL,
  /* .snapshot_from = */ NULL,
  /* .snapshot_to = */ NULL,

};

void
joystick_auto_init( void )
{
  input_detect_reset( &detector );
  module_register( &joystick_auto_module_info );
}

/* A new game: start again, keeping the types the joysticks have now */
static void
joystick_auto_reset( int hard_reset GCC_UNUSED )
{
  input_detect_reset( &detector );
}

static int
current( int which )
{
  switch( which ) {
  case 0: return settings_current.joystick_1_output;
  case 1: return settings_current.joystick_2_output;
  default: return settings_current.joystick_keyboard_output;
  }
}

/* The detector's player: 2 for joystick 2, 1 for the others */
static input_detect_type
choice( int which )
{
  return input_detect_choice( &detector, which == 1 ? 1 : 0 );
}

/* Change joystick <which> to <type>. A Kempston needs the interface, which
   is switched on if it's off; <running>: with the machine running, so it
   can be added straight away (otherwise the machine's own start does it) */
static void
change( int which, joystick_type_t type, int running )
{
  if( type == JOYSTICK_TYPE_KEMPSTON && !settings_current.joy_kempston ) {
    settings_current.joy_kempston = 1;
    if( running ) periph_update();
  }
  joystick_set_type( which, type );
}

/* Give joystick <which> the detector's choice, if it has one (<running>
   as for change()) */
static void
apply_choice( int which, int running )
{
  input_detect_type type = choice( which );

  if( type == INPUT_DETECT_NONE ) return;
  if( type == INPUT_DETECT_FULLER && !settings_current.fuller ) return;
  if( current( which ) == (int)type ) return;

  change( which, (joystick_type_t)type, running );
  joystick_auto_changed |= 1 << which;
}

void
joystick_auto_set( int which, int auto_on )
{
  if( which < 0 || which > JOYSTICK_KEYBOARD ) return;
  auto_on = !!auto_on;
  if( on[ which ] == auto_on ) return;

  on[ which ] = auto_on;
  joystick_auto_active = on[ 0 ] || on[ 1 ] || on[ JOYSTICK_KEYBOARD ];

  /* Until the detector knows, a Kempston (but joystick 2 is left alone:
     it only changes for a game on Interface 2 for two players). This can
     be called from periph_update(), so it doesn't call that itself */
  if( auto_on ) {
    if( choice( which ) != INPUT_DETECT_NONE )
      apply_choice( which, 0 );
    else if( which != 1 )
      change( which, JOYSTICK_TYPE_KEMPSTON, 0 );
  }
}

int
joystick_auto_get( int which )
{
  return ( which >= 0 && which <= JOYSTICK_KEYBOARD ) ? on[ which ] : 0;
}

/* Times the game's reads say nothing about its joystick: a tape loading,
   a recording playing back, the debugger, or TR-DOS (whose disk
   controller is at port 0x1f, where a Kempston would be) */
static int
ignoring( void )
{
  return rzx_playback || tape_is_playing() || beta_active ||
         debugger_mode != DEBUGGER_MODE_INACTIVE;
}

static libspectrum_byte
peek( libspectrum_word address )
{
  return readbyte_internal( address );
}

void
joystick_auto_read( libspectrum_word port )
{
  if( ignoring() ) return;
  input_detect_read( &detector, port, z80.pc.w, peek );
}

static void
trace_window( const struct input_detect_window *w )
{
  int i;

  if( !trace_checked ) {
    const char *name = getenv( "FUSE_INPUT_TRACE" );
    trace_checked = 1;
    if( name && *name ) trace = fopen( name, "w" );
  }
  if( !trace ) return;

  fprintf( trace, "frame %lu: rows", (unsigned long)spectrum_get_frame_count() );
  for( i = 0; i < 8; i++ ) fprintf( trace, " %d", w->seen[ i ] );
  fprintf( trace, " bits f7=%02x ef=%02x kempston %d fuller %d: says %s/%s,"
           " choice %s/%s%s\n",
           w->row_bits[ INPUT_DETECT_ROW_15 ],
           w->row_bits[ INPUT_DETECT_ROW_60 ], w->seen[ 8 ], w->seen[ 9 ],
           input_detect_name( w->says[ 0 ] ), input_detect_name( w->says[ 1 ] ),
           input_detect_name( input_detect_choice( &detector, 0 ) ),
           input_detect_name( input_detect_choice( &detector, 1 ) ),
           w->changed ? " CHANGED" : "" );
  fflush( trace );
}

void
joystick_auto_frame( void )
{
  struct input_detect_window w;
  int which;

  if( ignoring() ) return;

  input_detect_fuller( &detector, settings_current.fuller );
  if( !input_detect_frame_end( &detector, &w ) ) return;

  trace_window( &w );

  if( w.changed )
    for( which = 0; which <= JOYSTICK_KEYBOARD; which++ )
      if( on[ which ] ) apply_choice( which, 1 );
}
