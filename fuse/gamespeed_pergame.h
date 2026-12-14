/* gamespeed_pergame.h: per-game Game Speed settings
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

#ifndef FUSE_GAMESPEED_PERGAME_H
#define FUSE_GAMESPEED_PERGAME_H

#include <stddef.h>

/* Per-game Game Speed settings (see gamespeed_pergame.c). The file layer is
   off where there's no configuration directory (the libretro core) */

/* A 16 hex digit fingerprint of a file's contents, into fingerprint[ 17 ] */
void spectrum_gamespeed_fingerprint( const unsigned char *buffer,
                                     size_t length, char *fingerprint );

/* A file has been loaded */
void spectrum_gamespeed_media( const char *fingerprint, const char *filename,
                               int resets, int snapshot );

/* The tape has started playing */
void spectrum_gamespeed_tape_played( void );

/* Options -> Game Speed has been changed (also declared in fuse.h) */
void spectrum_gamespeed_dialog_done( void );

/* A snapshot has been saved */
void spectrum_gamespeed_snapshot_saved( const unsigned char *buffer,
                                        size_t length, const char *filename );

/* Around a write of Fuse's configuration: starting is non-zero before it,
   0 after */
void spectrum_gamespeed_config_write( int starting );

/* The machine has been reset (called from spectrum.c) */
void gamespeed_machine_reset( void );

#endif			/* #ifndef FUSE_GAMESPEED_PERGAME_H */
