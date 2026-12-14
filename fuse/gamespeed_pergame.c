/* gamespeed_pergame.c: per-game Game Speed settings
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
#include <string.h>

#include "compat.h"
#include "gamespeed_pergame.h"
#include "settings.h"
#include "ui/ui.h"

/* Per-game Game Speed settings.

   Games are recognised by a fingerprint of the file loaded (so renaming or
   moving it doesn't matter), and their settings kept in a small text file
   next to Fuse's own configuration, one line per game:

     <fingerprint> <target frame rate>[s] <file name>

   where the "s" (for static) marks a game with dynamic game speed off.
   Only games with a target frame rate (game speed on) are listed. The
   rules:

   - Loading a listed file, by any route, applies its settings.
   - Loading a snapshot, or opening a file that resets the machine to load
     it, starts a new game: an unlisted one gets the normal settings.
   - Inserting an unlisted tape or disk without a reset (side 2, a data
     tape) keeps the current settings, unless the machine has been reset
     since the current game was last played: then it's a new game.
   - A reset ends a game that came from a snapshot (its contents are gone);
     a game on tape or disk stays current while that media is inserted, so
     resetting and loading it again keeps its settings.
   - Changing Options -> Game Speed while a game is current saves it for
     that game (or removes it, if game speed is now off).
   - Saving a snapshot with game speed on lists the snapshot too.

   The normal settings are kept aside while a game's are in use, and put
   back for any write of Fuse's configuration, so a game's settings never
   become the defaults. */

#define GAMESPEED_FILE_NAME "fuse-gamespeed.cfg"
#define GAMESPEED_NAME_LENGTH 256

typedef struct gamespeed_entry {
  char fingerprint[ 17 ];
  int fps;
  int dynamic;                          /* dynamic game speed */
  char name[ GAMESPEED_NAME_LENGTH ];
} gamespeed_entry;

static gamespeed_entry *gamespeed_entries = NULL;
static size_t gamespeed_count = 0, gamespeed_allocated = 0;
static int gamespeed_loaded = 0;

static int gamespeed_game_active = 0;
static int gamespeed_game_from_snapshot = 0;
static int gamespeed_reset_pending = 0;
static char gamespeed_game_fingerprint[ 17 ];
static char gamespeed_game_name[ GAMESPEED_NAME_LENGTH ];

static int gamespeed_base_rate = 0;
static int gamespeed_base_dynamic = 1;
static int gamespeed_writing = 0, gamespeed_saved_rate;
static int gamespeed_saved_dynamic;

void
spectrum_gamespeed_fingerprint( const unsigned char *buffer, size_t length,
                                char *fingerprint )
{
  /* 64-bit FNV-1a */
  unsigned long long hash = 0xcbf29ce484222325ULL;
  size_t i;

  for( i = 0; i < length; i++ ) {
    hash ^= buffer[ i ];
    hash *= 0x100000001b3ULL;
  }
  snprintf( fingerprint, 17, "%016llx", hash );
}

static const char *
gamespeed_path( void )
{
  static char path[ PATH_MAX ];
  const char *dir = compat_get_config_path();

  /* No config directory (the libretro core has none: its per-game settings
     are the frontend's per-game core option overrides) means no per-game
     settings at all, rather than a file at the root of the current drive */
  if( !dir || !*dir ) return NULL;
  snprintf( path, sizeof( path ), "%s" FUSE_DIR_SEP_STR "%s", dir,
            GAMESPEED_FILE_NAME );
  return path;
}

/* Just the file name, without its directory */
static const char *
gamespeed_basename( const char *filename )
{
  const char *base = filename, *p;

  if( !filename ) return "";
  for( p = filename; *p; p++ )
    if( *p == '/' || *p == '\\' ) base = p + 1;
  return base;
}

static gamespeed_entry *
gamespeed_find( const char *fingerprint )
{
  size_t i;

  for( i = 0; i < gamespeed_count; i++ )
    if( !strcmp( gamespeed_entries[ i ].fingerprint, fingerprint ) )
      return &gamespeed_entries[ i ];
  return NULL;
}

static gamespeed_entry *
gamespeed_add( const char *fingerprint )
{
  gamespeed_entry *entry;

  if( gamespeed_count == gamespeed_allocated ) {
    size_t size = gamespeed_allocated ? 2 * gamespeed_allocated : 32;
    gamespeed_entry *bigger =
      realloc( gamespeed_entries, size * sizeof( *bigger ) );
    if( !bigger ) return NULL;
    gamespeed_entries = bigger;
    gamespeed_allocated = size;
  }

  entry = &gamespeed_entries[ gamespeed_count++ ];
  memset( entry, 0, sizeof( *entry ) );
  entry->dynamic = 1;
  snprintf( entry->fingerprint, sizeof( entry->fingerprint ), "%s",
            fingerprint );
  return entry;
}

static void
gamespeed_load( void )
{
  const char *path;
  FILE *f;
  char line[ 512 ];

  if( gamespeed_loaded ) return;
  gamespeed_loaded = 1;

  path = gamespeed_path(); if( !path ) return;
  f = fopen( path, "r" );
  if( !f ) {
    /* On Windows, gamespeed_save() removes the old file before renaming
       the new one: if it got no further, the settings are in the new one */
    char temp[ PATH_MAX + 4 ];
    snprintf( temp, sizeof( temp ), "%s.tmp", path );
    f = fopen( temp, "r" ); if( !f ) return;
  }

  while( fgets( line, sizeof( line ), f ) ) {
    char fingerprint[ 17 ];
    int fps, used = 0, dynamic = 1;
    gamespeed_entry *entry;
    char *name;
    size_t n;

    if( line[0] == '#' ) continue;
    if( sscanf( line, " %16[0-9a-fA-F] %d%n", fingerprint, &fps, &used ) < 2 )
      continue;
    /* "s" straight after the rate: dynamic game speed off ("static") */
    if( line[ used ] == 's' || line[ used ] == 'S' ) { dynamic = 0; used++; }
    while( line[ used ] == ' ' || line[ used ] == '\t' ) used++;
    if( strlen( fingerprint ) != 16 || fps <= 0 ) continue;

    entry = gamespeed_find( fingerprint );
    if( !entry ) entry = gamespeed_add( fingerprint );
    if( !entry ) break;

    entry->fps = fps;
    entry->dynamic = dynamic;
    name = line + used;
    n = strlen( name );
    while( n && ( name[ n - 1 ] == '\n' || name[ n - 1 ] == '\r' ) )
      name[ --n ] = '\0';
    snprintf( entry->name, sizeof( entry->name ), "%s", name );
  }

  fclose( f );
}

/* Write the file under another name and only put it in place of the old
   one once it's all written, so a full disk or a crash part way through
   can't lose everyone's settings */
static void
gamespeed_save( void )
{
  const char *path = gamespeed_path();
  char temp[ PATH_MAX + 4 ];             /* gamespeed_path() + ".tmp" */
  FILE *f;
  size_t i;
  int error = 0;

  if( !path ) return;
  snprintf( temp, sizeof( temp ), "%s.tmp", path );

  f = fopen( temp, "w" );
  if( !f ) {
    ui_error( UI_ERROR_ERROR, "couldn't write game speed settings to %s",
              temp );
    return;
  }

  if( fprintf( f, "# Fuse per-game Game Speed settings: written by Fuse, but"
                  " you can edit it.\n"
                  "# <fingerprint of the file> <target frame rate>"
                  "[s if dynamic game speed is off] <file name>\n" ) < 0 )
    error = 1;
  for( i = 0; i < gamespeed_count && !error; i++ )
    if( fprintf( f, "%s %d%s %s\n", gamespeed_entries[ i ].fingerprint,
                 gamespeed_entries[ i ].fps,
                 gamespeed_entries[ i ].dynamic ? "" : "s",
                 gamespeed_entries[ i ].name ) < 0 )
      error = 1;
  if( fclose( f ) ) error = 1;

#if defined WIN32 || defined _WIN32
  /* Windows' rename() won't replace a file. By here the new file is all
     written, and gamespeed_load() falls back on it */
  if( !error ) remove( path );
#endif
  if( error || rename( temp, path ) ) {
    ui_error( UI_ERROR_ERROR, "couldn't write game speed settings to %s",
              path );
    remove( temp );
  }
}

static void
gamespeed_remove( const char *fingerprint )
{
  gamespeed_entry *entry = gamespeed_find( fingerprint );
  size_t i;

  if( !entry ) return;
  i = entry - gamespeed_entries;
  memmove( &gamespeed_entries[ i ], &gamespeed_entries[ i + 1 ],
           ( gamespeed_count - i - 1 ) * sizeof( *entry ) );
  gamespeed_count--;
}

/* The normal settings, set aside while a game's own are in use */
static void
gamespeed_keep_base( void )
{
  gamespeed_base_rate = settings_current.game_rate;
  gamespeed_base_dynamic = settings_current.game_speed_dynamic;
}

static void
gamespeed_restore_base( void )
{
  settings_current.game_rate = gamespeed_base_rate;
  settings_current.game_speed_dynamic = gamespeed_base_dynamic;
}

static void
gamespeed_become_current( const char *fingerprint, const char *filename,
                          int snapshot )
{
  snprintf( gamespeed_game_fingerprint, sizeof( gamespeed_game_fingerprint ),
            "%s", fingerprint );
  snprintf( gamespeed_game_name, sizeof( gamespeed_game_name ), "%s",
            gamespeed_basename( filename ) );
  gamespeed_game_active = 1;
  gamespeed_game_from_snapshot = snapshot;
  gamespeed_reset_pending = 0;
}

/* A file has been loaded (<fingerprint> taken before loading, as loading a
   disk can change its buffer): <resets> if it replaced the machine's state
   (a snapshot, or a file opened with automatic loading) */
void
spectrum_gamespeed_media( const char *fingerprint, const char *filename,
                          int resets, int snapshot )
{
  gamespeed_entry *entry;

  /* Without per-game settings, the settings are left entirely alone: no
     game ever becomes current, so nothing is set aside or put back */
  if( !gamespeed_path() ) return;

  gamespeed_load();
  entry = gamespeed_find( fingerprint );

  if( entry ) {
    if( !gamespeed_game_active ) gamespeed_keep_base();
    gamespeed_become_current( fingerprint, filename, snapshot );
    settings_current.game_rate = entry->fps;
    settings_current.game_speed_dynamic = entry->dynamic;
  } else if( resets || !gamespeed_game_active || gamespeed_reset_pending ) {
    /* A new game we don't know: the normal settings */
    if( gamespeed_game_active ) gamespeed_restore_base();
    else gamespeed_keep_base();
    gamespeed_become_current( fingerprint, filename, snapshot );
  }
  /* Otherwise: an unlisted tape or disk inserted mid-game (side 2, a data
     tape), so carry on with the current game's settings */
}

/* The machine has been reset */
void
gamespeed_machine_reset( void )
{
  if( !gamespeed_game_active ) return;

  if( gamespeed_game_from_snapshot ) {
    gamespeed_restore_base();
    gamespeed_game_active = 0;
  } else {
    gamespeed_reset_pending = 1;
  }
}

/* The tape has started playing: the current game is being played again */
void
spectrum_gamespeed_tape_played( void )
{
  gamespeed_reset_pending = 0;
}

/* Options -> Game Speed has been changed */
void
spectrum_gamespeed_dialog_done( void )
{
  if( !gamespeed_game_active ) return;    /* the normal settings changed */

  gamespeed_load();
  if( settings_current.game_rate > 0 ) {
    gamespeed_entry *entry = gamespeed_find( gamespeed_game_fingerprint );
    if( !entry ) entry = gamespeed_add( gamespeed_game_fingerprint );
    if( !entry ) return;
    entry->fps = settings_current.game_rate;
    entry->dynamic = settings_current.game_speed_dynamic;
    snprintf( entry->name, sizeof( entry->name ), "%s", gamespeed_game_name );
  } else {
    gamespeed_remove( gamespeed_game_fingerprint );
  }
  gamespeed_save();
}

/* A snapshot has been saved: with game speed on, list it too */
void
spectrum_gamespeed_snapshot_saved( const unsigned char *buffer, size_t length,
                                   const char *filename )
{
  char fingerprint[ 17 ];
  gamespeed_entry *entry;

  if( !buffer || settings_current.game_rate <= 0 || !gamespeed_path() )
    return;

  gamespeed_load();
  spectrum_gamespeed_fingerprint( buffer, length, fingerprint );
  entry = gamespeed_find( fingerprint );
  if( !entry ) entry = gamespeed_add( fingerprint );
  if( !entry ) return;
  entry->fps = settings_current.game_rate;
  entry->dynamic = settings_current.game_speed_dynamic;
  snprintf( entry->name, sizeof( entry->name ), "%s",
            gamespeed_basename( filename ) );
  gamespeed_save();
}

/* Around a write of Fuse's configuration: put the normal settings in place
   while a game's own are in use */
void
spectrum_gamespeed_config_write( int starting )
{
  if( starting ) {
    gamespeed_writing = gamespeed_game_active;
    if( !gamespeed_writing ) return;
    gamespeed_saved_rate = settings_current.game_rate;
    gamespeed_saved_dynamic = settings_current.game_speed_dynamic;
    gamespeed_restore_base();
  } else if( gamespeed_writing ) {
    settings_current.game_rate = gamespeed_saved_rate;
    settings_current.game_speed_dynamic = gamespeed_saved_dynamic;
    gamespeed_writing = 0;
  }
}
