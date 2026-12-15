/* joystick_auto.h: joysticks set to auto take the type the game reads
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

#ifndef FUSE_JOYSTICK_AUTO_H
#define FUSE_JOYSTICK_AUTO_H

#include "libspectrum.h"

/* Joysticks 1 and 2 and the keyboard joystick can be set to auto: then the
   input detector (input_detect.c) watches the ports the game reads, and
   the joystick is changed to whichever type the game is reading. Joystick
   1 and the keyboard joystick take the detector's choice for player 1, and
   joystick 2 its choice for player 2 (only ever Sinclair 2, for a game on
   Interface 2 for two players). Until it knows, joystick 1 or the keyboard
   joystick on auto is a Kempston, the commonest; and the Kempston
   interface is switched on when one is chosen. */

/* Non-zero while a joystick is on auto: readport() and the frame end tell
   us about the game then */
extern int joystick_auto_active;

/* Bits (1 << which) for joysticks whose type auto has changed, for the UI
   to say so and clear */
extern int joystick_auto_changed;

void joystick_auto_init( void );

/* Put joystick <which> (0, 1 or JOYSTICK_KEYBOARD) on auto, or take it
   off. If that switches the Kempston interface on, it's added at the next
   periph_update() */
void joystick_auto_set( int which, int on );
int joystick_auto_get( int which );

/* The CPU has read <port> */
void joystick_auto_read( libspectrum_word port );

/* A frame has ended */
void joystick_auto_frame( void );

#endif			/* #ifndef FUSE_JOYSTICK_AUTO_H */
