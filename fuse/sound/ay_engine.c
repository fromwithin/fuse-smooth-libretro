/* ay_engine.c: AY-3-8912 sound generation
   Copyright (c) 2000-2026 Russell Marks, Matan Ziv-Av, Philip Kendall,
                           Fredrick Meunier, Patrik Rak

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; either version 2 of the License, or
   (at your option) any later version.
*/

#include "config.h"

#include <string.h>

#include "machine.h"
#include "periph.h"
#include "peripherals/sound/ay.h"
#include "sound.h"
#include "sound/audio_timeline.h"
#include "sound/ay_engine.h"

/* A frame cannot normally contain this many AY writes, but retaining a large
 * fixed queue avoids dropping deliberately dense sample playback. */
#define AY_CHANGE_MAX 8000
#define AY_CHANNELS 3
/* The chip has 16 distinct volume levels and 16 envelope steps. */
#define AY_ENV_STEPS 16
#define AY_ENV_CONT 8
#define AY_ENV_ATTACK 4
#define AY_ENV_ALT 2
#define AY_ENV_HOLD 1
/* Tone and noise divide the AY clock by 16. Spectrum machines and clones
 * normally derive that clock by dividing the processor clock by two. */
#define AY_CLOCK_DIVISOR 16
#define AY_CLOCK_RATIO 2
/* All three channels together approximately match the ULA beeper. The total
 * must fit the historical 7-bit mix: 50 + 2 + 3 * 24 = 124. */
#define AMPL_AY_TONE ( 24 * 256 )

struct ay_change {
  libspectrum_dword tstates;
  unsigned char reg, val;
};

/* TurboSound (fuse-libretro): chip 0 is the machine's own AY, chip 1 the
 * second chip of a NedoPC TurboSound, selected by peripherals/sound/ay.c.
 * Each chip keeps its own synthesis state and Blip_Synths; both mix into the
 * same output buffers. Chip 1 is only rendered while ay_turbosound_enabled is
 * set, so with TurboSound off the output is exactly that of a single AY. */
#define AY_CHIPS 2

typedef struct ay_chip {
  struct ay_change changes[AY_CHANGE_MAX];
  int change_count, change_position;
  /* Next tick in the current frame; carry its phase across video
     boundaries. */
  libspectrum_dword next_tick;
  int previous[AY_CHANNELS];
  libspectrum_byte registers[AY_REGISTERS];
  unsigned int tone_tick[AY_CHANNELS], tone_high[AY_CHANNELS];
  unsigned int tone_period[AY_CHANNELS], noise_period, env_period;
  unsigned int noise_tick, tone_cycles, env_cycles;
  unsigned int env_internal_tick, env_tick;
  int rng, noise_toggle, env_first, env_reverse;
  int env_counter;
  Blip_Synth *synths[AY_CHANNELS];
  Blip_Synth *right_synths[AY_CHANNELS];
} ay_chip;

static ay_chip chips[AY_CHIPS] = {
  { .rng = 1, .env_first = 1, .env_counter = AY_ENV_STEPS - 1 },
  { .rng = 1, .env_first = 1, .env_counter = AY_ENV_STEPS - 1 },
};
static unsigned int levels[AY_ENV_STEPS];

static void
ay_state_reset( ay_chip *chip )
{
  int i;

  chip->noise_tick = chip->noise_period = 0;
  chip->env_internal_tick = chip->env_tick = chip->env_period = 0;
  chip->tone_cycles = chip->env_cycles = 0;
  for( i = 0; i < AY_CHANNELS; i++ ) {
    chip->tone_tick[i] = chip->tone_high[i] = 0;
    chip->tone_period[i] = 1;
  }
  chip->change_count = chip->change_position = 0;
  chip->next_tick = 0;
  memset( chip->previous, 0, sizeof( chip->previous ) );
}

static void
ay_levels_init( void )
{
  /* Based on Matthew Westcott's December 2001 comp.sys.sinclair
   * measurements, with Russell Marks's follow-up adjustment intended
   * to model the AY as used in a Spectrum, then scaled to the internal
   * amplitude range. */
  static const int measured_levels[AY_ENV_STEPS] = {
    0x0000, 0x0385, 0x053D, 0x0770, 0x0AD7, 0x0FD5, 0x15B0, 0x230C,
    0x2B4C, 0x43C1, 0x5A4B, 0x732F, 0x9204, 0xAFF1, 0xD921, 0xFFFF
  };
  int i;

  for( i = 0; i < AY_ENV_STEPS; i++ )
    levels[i] = ( measured_levels[i] * AMPL_AY_TONE + 0x8000 ) / 0xffff;
}

static Blip_Synth *
ay_new_synth( double gain )
{
  Blip_Synth *synth = new_Blip_Synth();
  blip_synth_set_volume( synth, gain );
  blip_synth_set_treble_eq( synth, 0.0 );
  return synth;
}

int
ay_engine_init( int volume, int stereo )
{
  int i, c, middle;
  double gain = volume < 0 ? 0.0 : volume > 100 ? 1.0 : volume / 100.0;

  ay_levels_init();

  if( stereo == SOUND_STEREO_AY_ACB ) middle = 2;
  else if( stereo == SOUND_STEREO_AY_ABC ) middle = 1;
  else middle = -1;

  for( c = 0; c < AY_CHIPS; c++ ) {
    ay_chip *chip = &chips[c];

    chip->change_position = 0;
    chip->next_tick = 0;
    memset( chip->previous, 0, sizeof( chip->previous ) );
    for( i = 0; i < AY_CHANNELS; i++ ) {
      chip->synths[i] = ay_new_synth( gain );
      chip->right_synths[i] = NULL;
    }
    if( middle >= 0 ) chip->right_synths[middle] = ay_new_synth( gain );
  }

  return 0;
}

void
ay_engine_end( void )
{
  int i, c;
  for( c = 0; c < AY_CHIPS; c++ ) {
    for( i = 0; i < AY_CHANNELS; i++ ) {
      delete_Blip_Synth( &chips[c].synths[i] );
      delete_Blip_Synth( &chips[c].right_synths[i] );
    }
  }
}

void
ay_engine_set_outputs( Blip_Buffer *left, Blip_Buffer *right, int stereo )
{
  int middle = stereo == SOUND_STEREO_AY_ACB ? 2 : 1;
  int right_channel = stereo == SOUND_STEREO_AY_ACB ? 1 : 2;
  int i, c;

  for( c = 0; c < AY_CHIPS; c++ ) {
    ay_chip *chip = &chips[c];

    if( stereo == SOUND_STEREO_AY_NONE ) {
      for( i = 0; i < AY_CHANNELS; i++ )
        blip_synth_set_output( chip->synths[i], left );
      continue;
    }

    blip_synth_set_output( chip->synths[0], left );
    blip_synth_set_output( chip->synths[middle], left );
    blip_synth_set_output( chip->synths[right_channel], right );
    blip_synth_set_output( chip->right_synths[middle], right );
  }
}

static void
ay_apply_change( ay_chip *chip, const struct ay_change *change )
{
  int reg = change->reg;
  int channel;

  chip->registers[reg] = change->val;
  if( reg <= 5 ) {
    channel = reg >> 1;
    chip->tone_period[channel] = chip->registers[reg & ~1] |
                                 ( chip->registers[reg | 1] & 15 ) << 8;
    if( !chip->tone_period[channel] ) chip->tone_period[channel] = 1;
    /* Keep phase bounded when a period changes. Getting this wrong makes the
     * vibrato in games such as Ghouls 'n' Ghosts sound scratchy. */
    if( chip->tone_tick[channel] >= chip->tone_period[channel] * 2 )
      chip->tone_tick[channel] %= chip->tone_period[channel] * 2;
  } else if( reg == 6 ) {
    chip->noise_tick = 0;
    chip->noise_period = chip->registers[6] & 31;
  } else if( reg == 11 || reg == 12 ) {
    chip->env_period = chip->registers[11] | ( chip->registers[12] << 8 );
  } else if( reg == 13 ) {
    chip->env_internal_tick = chip->env_tick = chip->env_cycles = 0;
    chip->env_first = 1;
    chip->env_reverse = 0;
    chip->env_counter = ( chip->registers[13] & AY_ENV_ATTACK ) ?
                        0 : AY_ENV_STEPS - 1;
  }
}

static void
ay_finish_envelope_cycle( ay_chip *chip, int shape )
{
  if( !( shape & AY_ENV_CONT ) ) {
    chip->env_counter = 0;
  } else if( shape & AY_ENV_HOLD ) {
    if( chip->env_first && ( shape & AY_ENV_ALT ) )
      chip->env_counter = chip->env_counter ? 0 : AY_ENV_STEPS - 1;
  } else if( shape & AY_ENV_ALT ) {
    chip->env_reverse = !chip->env_reverse;
  } else {
    chip->env_counter = ( shape & AY_ENV_ATTACK ) ? 0 : AY_ENV_STEPS - 1;
  }
  chip->env_first = 0;
}

static void
ay_advance_envelope( ay_chip *chip, int shape )
{
  if( chip->env_first || ( ( shape & AY_ENV_CONT ) &&
                           !( shape & AY_ENV_HOLD ) ) ) {
    chip->env_counter += chip->env_reverse ?
                         ( ( shape & AY_ENV_ATTACK ) ? -1 : 1 ) :
                         ( ( shape & AY_ENV_ATTACK ) ? 1 : -1 );
    if( chip->env_counter < 0 ) chip->env_counter = 0;
    if( chip->env_counter >= AY_ENV_STEPS )
      chip->env_counter = AY_ENV_STEPS - 1;
  }

  chip->env_internal_tick++;
  while( chip->env_internal_tick >= AY_ENV_STEPS ) {
    chip->env_internal_tick -= AY_ENV_STEPS;
    ay_finish_envelope_cycle( chip, shape );
  }
}

static int
ay_clock_envelope( ay_chip *chip, int shape )
{
  int noise_count = 0;

  chip->env_cycles += AY_CLOCK_DIVISOR;
  while( chip->env_cycles >= AY_CLOCK_DIVISOR ) {
    chip->env_cycles -= AY_CLOCK_DIVISOR;
    noise_count++;
    chip->env_tick++;
    while( chip->env_tick >= chip->env_period ) {
      chip->env_tick -= chip->env_period;
      ay_advance_envelope( chip, shape );
      if( !chip->env_period ) break;
    }
  }
  return noise_count;
}

static int
ay_channel_output( ay_chip *chip, int channel, int envelope_level,
                   unsigned int tone_count )
{
  /* Volume bit 4 selects the envelope; otherwise the low nibble selects a
   * fixed level. With both tone and noise disabled, the selected level passes
   * through unchanged, which software uses for sample playback. */
  int volume = chip->registers[8 + channel];
  int output = volume & 16 ? envelope_level : levels[volume & 15];
  int mixer = chip->registers[7];

  if( !( mixer & ( 1 << channel ) ) ) {
    chip->tone_tick[channel] += tone_count;
    if( chip->tone_tick[channel] >= chip->tone_period[channel] ) {
      chip->tone_tick[channel] -= chip->tone_period[channel];
      chip->tone_high[channel] = !chip->tone_high[channel];
    }
    if( !chip->tone_high[channel] ) output = 0;
  }
  if( !( mixer & ( 0x08 << channel ) ) && chip->noise_toggle ) output = 0;
  return output;
}

static void
ay_emit_channel( ay_chip *chip, int channel, libspectrum_dword at_tstates,
                 int output )
{
  if( chip->previous[channel] == output ) return;
  blip_synth_update( chip->synths[channel], at_tstates, output );
  if( chip->right_synths[channel] )
    blip_synth_update( chip->right_synths[channel], at_tstates, output );
  chip->previous[channel] = output;
}

static void
ay_clock_noise( ay_chip *chip, int count )
{
  chip->noise_tick += count;
  while( chip->noise_tick >= chip->noise_period ) {
    chip->noise_tick -= chip->noise_period;
    /* The 17-bit LFSR exposes bit 0 and feeds back bit 0 XOR bit 1. The mask
     * applies the taps at bits 14 and 17 without unpredictable branches. */
    chip->noise_toggle ^= ( chip->rng ^ ( chip->rng >> 1 ) ) & 1;
    chip->rng = ( chip->rng >> 1 ) ^ ( 0x12000 & -( chip->rng & 1 ) );
    if( !chip->noise_period ) break;
  }
}

static void
ay_render_chip( ay_chip *chip, libspectrum_dword endpoint )
{
  libspectrum_dword f;

  for( f = chip->next_tick; f < endpoint;
       f += AY_CLOCK_DIVISOR * AY_CLOCK_RATIO ) {
    unsigned int tone_count;
    int noise_count, channel;
    int envelope_level;

    while( chip->change_position < chip->change_count &&
           f >= chip->changes[chip->change_position].tstates )
      ay_apply_change( chip, &chip->changes[chip->change_position++] );

    envelope_level = levels[chip->env_counter];
    noise_count = ay_clock_envelope( chip, chip->registers[13] );
    chip->tone_cycles += AY_CLOCK_DIVISOR;
    tone_count = chip->tone_cycles >> 3;
    chip->tone_cycles &= 7;

    for( channel = 0; channel < AY_CHANNELS; channel++ )
      ay_emit_channel(
        chip, channel, sound_interval_clock( f ),
        ay_channel_output( chip, channel, envelope_level, tone_count ) );
    ay_clock_noise( chip, noise_count );
  }
  chip->next_tick = f;
}

/* TurboSound's second chip while the option is off: no new output, but a
 * chip switched off mid-note must not leave its last level standing in the
 * mix, and its queued register writes (from a snapshot load, say) are folded
 * into its state so it resumes correctly if TurboSound is switched back on. */
static void
ay_silence_chip( ay_chip *chip, libspectrum_dword endpoint )
{
  int channel;

  /* Check the synths' own levels: previous[] is cleared every frame. */
  for( channel = 0; channel < AY_CHANNELS; channel++ ) {
    if( chip->synths[channel] && chip->synths[channel]->impl.last_amp )
      blip_synth_update( chip->synths[channel], 0, 0 );
    if( chip->right_synths[channel] &&
        chip->right_synths[channel]->impl.last_amp )
      blip_synth_update( chip->right_synths[channel], 0, 0 );
    chip->previous[channel] = 0;
  }
  while( chip->change_position < chip->change_count )
    ay_apply_change( chip, &chip->changes[chip->change_position++] );
  chip->next_tick = endpoint;
}

void
ay_engine_render( libspectrum_dword endpoint )
{
  if( !( periph_is_active( PERIPH_TYPE_FULLER ) ||
         periph_is_active( PERIPH_TYPE_MELODIK ) ||
         machine_current->capabilities & LIBSPECTRUM_MACHINE_CAPABILITY_AY ) )
    return;

  ay_render_chip( &chips[0], endpoint );

  if( ay_turbosound_enabled )
    ay_render_chip( &chips[1], endpoint );
  else
    ay_silence_chip( &chips[1], endpoint );
}

void
ay_engine_write_chip( int chip_index, int reg, int val, libspectrum_dword now )
{
  ay_chip *chip = &chips[ chip_index ? 1 : 0 ];

  /* Writes are queued with their tstate and applied by ay_engine_render(), so
   * sub-frame register changes retain their original timing. */
  if( chip->change_count >= AY_CHANGE_MAX ) return;
  chip->changes[chip->change_count].tstates = now;
  chip->changes[chip->change_count].reg = reg & 15;
  chip->changes[chip->change_count].val = val;
  chip->change_count++;
}

void
ay_engine_write( int reg, int val, libspectrum_dword now )
{
  ay_engine_write_chip( 0, reg, val, now );
}

void
ay_engine_reset( void )
{
  int i, c;

  for( c = 0; c < AY_CHIPS; c++ ) {
    ay_chip *chip = &chips[c];

    ay_state_reset( chip );
    /* A reset must not replay time whose PCM has already been extracted.
       Retain the legacy frame-local tick lattice, not a lattice at the
       cut. */
    chip->next_tick = ( ( sound_audio_position() +
                          AY_CLOCK_DIVISOR * AY_CLOCK_RATIO - 1 ) /
                        ( AY_CLOCK_DIVISOR * AY_CLOCK_RATIO ) ) *
                      ( AY_CLOCK_DIVISOR * AY_CLOCK_RATIO );
    memset( chip->registers, 0, sizeof( chip->registers ) );
    for( i = 0; i < AY_REGISTERS; i++ ) ay_engine_write_chip( c, i, 0, 0 );
  }
}

/* Test-support accessors used by the regression tests in
 * unittests/unittests.c: the frame-relative offset of the next AY
 * rendering tick and the engine's register copy (chip A). */
libspectrum_dword
ay_engine_next_tick_offset( void )
{
  return chips[0].next_tick;
}

libspectrum_byte
ay_engine_register_value( int reg )
{
  return chips[0].registers[ reg & 15 ];
}

void
ay_engine_end_frame( void )
{
  libspectrum_dword frame = machine_current->timings.tstates_per_frame;
  int i, c;

  for( c = 0; c < AY_CHIPS; c++ ) {
    ay_chip *chip = &chips[c];

    /* Preserve master's continuous AY grid and unconsumed tail writes while
       rebasing the resumable renderer to the following video frame. */
    chip->next_tick = chip->next_tick >= frame ? chip->next_tick - frame : 0;
    chip->change_count -= chip->change_position;
    if( chip->change_count ) {
      memmove( chip->changes, chip->changes + chip->change_position,
               chip->change_count * sizeof( chip->changes[0] ) );
      for( i = 0; i < chip->change_count; i++ )
        chip->changes[i].tstates = chip->changes[i].tstates > frame ?
                                   chip->changes[i].tstates - frame : 0;
    }
    chip->change_position = 0;
    memset( chip->previous, 0, sizeof( chip->previous ) );
  }
}
