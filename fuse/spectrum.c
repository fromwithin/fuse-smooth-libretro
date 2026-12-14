/* spectrum.c: Generic Spectrum routines
   Copyright (c) 1999-2017 Philip Kendall, Darren Salt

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

   Author contact information:

   E-mail: philip-fuse@shadowmagic.org.uk

*/

#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libspectrum.h"

#include "compat.h"
#include "debugger/debugger.h"
#include "display.h"
#include "event.h"
#include "keyboard.h"
#include "infrastructure/startup_manager.h"
#include "loader.h"
#include "loop_detect.h"
#include "machine.h"
#include "memory_pages.h"
#include "module.h"
#include "peripherals/joystick_auto.h"
#include "peripherals/printer.h"
#include "peripherals/ula.h"
#include "phantom_typist.h"
#include "psg.h"
#include "rzx.h"
#include "settings.h"
#include "sound.h"
#include "spectrum.h"
#include "tape.h"
#include "tape_internals.h"
#include "timer/timer.h"
#include "ui/ui.h"
#include "ui/uijoystick.h"
#include "z80/z80.h"

/* 1040 KB of RAM */
libspectrum_byte RAM[ SPECTRUM_RAM_PAGES ][0x4000] = { { 0 } };

/* How many tstates have elapsed since the last interrupt? (or more
   precisely, since the ULA last pulled the /INT line to the Z80 low) */
libspectrum_dword tstates;

/* Contention patterns */
static int contention_pattern_65432100[] = { 5, 4, 3, 2, 1, 0, 0, 6 };
static int contention_pattern_76543210[] = { 5, 4, 3, 2, 1, 0, 7, 6 };

/* Event */
int spectrum_frame_event;

/* Debugger variable prefix */
static const char * const debugger_type_string = "spectrum";

/* Debugger variable for frame count */
static const char * const frame_count_name = "frames";

/* Count of frames since last reset */
static libspectrum_dword frames_since_reset;
static libspectrum_word last_floating_bus_amstrad_value = 0xff;

static void game_speed_reset( void );

static void
spectrum_reset( int hard_reset )
{
  frames_since_reset = 0;
  game_speed_reset();
  gamespeed_machine_reset();
}

static module_info_t module_info = {
  /* .reset = */ spectrum_reset,
  /* .romcs = */ NULL,
  /* .snapshot_enabled = */ NULL,
  /* .snapshot_from = */ NULL,
  /* .snapshot_to = */ NULL
};

/* Game speed: elastic frames and the frame-rate governor.

   Two ways of taking the slowdown out of games, chosen per game:

   - Elastic frames, for games that sync to the 50 Hz interrupt (they HALT,
     or wait in a polling loop, until the next one). When a frame should end
     and the game is still in the middle of its update, the end of the frame
     (and so the interrupt) is put off until it has finished, so the game
     never misses an interrupt. Real-time pacing still happens once a frame,
     so the extra CPU time is free.
     A frame is never put off past the game starting its next update (it
     reads the keyboard again), nor while it's doing something that takes
     far longer than an update usually does, or playing a tune on the
     beeper: stretching would only fast-forward those.

   - The governor, for games that don't sync (they run their main loop flat
     out, and slow down when there's more to do). Each pass round the main
     loop is an update; frames are made longer or shorter so the game gets
     just enough CPU time for the target number of updates a second.

   Both need to know when the game's updates start and end. Mostly that's
   from its main loop, which the loop detector finds once a second ("a
   window") from the backward jumps the CPU takes. A game that reads the
   keyboard once an update is paced by that instead, as some games' loops
   don't show their updates at all.

   Settings: a target frame rate (settings_current.game_rate,
   --force-frame-rate) turns this on: each game gets whichever of elastic
   frames and the governor suits it, held to the target rate. 0 is off.

   settings_current.game_speed_dynamic (on by default) keeps all of this
   under review as the game runs: the way of pacing it is decided again
   whenever the evidence changes, and the speed-up is held back while the
   game seems to be doing something other than its usual updates (a long
   pause between them, a tune, an update far longer than usual). With it
   off, the way of pacing the game is fixed once it has first been decided,
   and nothing holds the speed-up back. For a game that the checks misjudge
   (a 3D game that is just slow to draw some rooms, say), that keeps it at
   the target rate throughout.

   Set FUSE_ELASTIC_TRACE and FUSE_LOOP_TRACE to file names to log what's
   happening frame by frame and window by window.

   The loop detector itself is in loop_detect.c, and per-game settings in
   gamespeed_pergame.c. */

/* How often to look at a frame that's running past its normal end */
#define ELASTIC_CHECK_TSTATES 224

/* The most a frame may be stretched, in extra frames' worth of tstates. A
   heavy game (Out Run needs about 8 frames of CPU per update) needs a lot of
   headroom */
#define ELASTIC_MAX_EXTRA_FRAMES 11

/* ...but where we only know the game HALTs (not how it waits), a misjudged
   game runs at the cap until the safety net steps in, so keep that lower */
#define ELASTIC_MAX_EXTRA_FRAMES_HALT 3

/* Safety net: stop stretching after this many frames in a row hit the
   limit, and start again once this many of the last 10 end in a HALT */
#define ELASTIC_SUSPEND_AFTER 10
#define ELASTIC_RESUME_AFTER 5

/* A game that waits round its main loop only gets HALT mode while it's
   HALTing in at least this many frames a second */
#define ELASTIC_HALTING 5

/* The CPU counts as waiting if, over this many checks in a row, it has
   written nothing to memory and its PC has stayed within this many bytes */
#define ELASTIC_WAIT_CHECKS 12
#define ELASTIC_WAIT_SPAN 24

/* Governor: boost limits, and how many passes the work is averaged over
   (passes are often uneven: logic one pass, redrawing the next) */
#define GOV_MAX_BOOST ( 1 + ELASTIC_MAX_EXTRA_FRAMES )
#define GOV_MIN_BOOST 0.6
#define GOV_PASSES 8

/* Updates remembered, to know how long one usually takes */
#define UPDATE_HISTORY 8

/* The loop detector's window (see loop_detect.h) */
#define WINDOW_FRAMES LOOP_DETECT_WINDOW_FRAMES

/* Keyboard and joystick reads less than this many tstates apart are one
   scan (or, if it goes on, the game polling) */
#define INPUT_SCAN_GAP 2000
#define INPUT_GAPS 12
#define INPUT_PLACES 8

/* Speaker toggles closer together than this are a tone being played (one
   of about 90 Hz or more) */
#define BEEPER_TONE_GAP 20000

/* A change of mode, or of how the governor is paced, needs the evidence to
   say so for this many windows running */
#define SETTLE_WINDOWS 2

/* ...except that a game paced by elastic frames' key mode only goes over to
   the governor after this many: such a game waits for the interrupt, but
   in busy scenes it can go a few seconds without being seen to */
#define KEY_MODE_SETTLE_WINDOWS 6

/* Counted by writebyte(), while spectrum_loop_detect_active: CPU writes to
   memory, and to the screen */
libspectrum_dword spectrum_cpu_writes = 0;
libspectrum_dword spectrum_screen_writes = 0;

/* Non-zero when the CPU hooks should tell us about jumps, CALLs and reads */
int spectrum_loop_detect_active = 0;

/* Emulated tstates in all the frames before this one: a clock that doesn't
   go back at each frame end */
static unsigned long long time_base = 0;


/* The loop detector, which finds the game's main loop and locks onto it.
   Game speed holds the lock while the way of pacing the game is fixed
   (automode.fixed) */
static struct loop_detector detector;

/* The game's main loop, once the detector has locked onto it */
static struct {
  int have_pass;
  unsigned long long last_pass;         /* when it last went round */
  int frame_passes;                     /* this frame */
  int window_short;                     /* short passes this window */
  int window_sparse;                    /* frames this window with < 2 */
  /* Most of its passes are shorter than a frame: the game waits round it
     for the interrupt (this window or last; and ever, since it was locked) */
  int waits, waits_last, waiter;
  /* The lengths of its recent long passes (updates), in tstates */
  double updates[ UPDATE_HISTORY ];
  int update_next, update_count;
} mainloop;

/* Elastic frames */
static struct {
  int stretching;                   /* running past the normal frame end */
  int stretch_scans;                /* keyboard scans since it started */
  unsigned long long frame_beep;    /* time playing the beeper this frame */
  libspectrum_dword frame_length;   /* the frame just ended, if not normal */
  /* Interrupts since the game's last update ended */
  int busy_frames;
  /* Safety net */
  int misses, suspended;
  unsigned halt_history;
  /* Waiting-loop check */
  int wait_run;
  libspectrum_word wait_lo, wait_hi;
  libspectrum_dword last_writes;
  /* When the game last HALTed at a frame end, and last took an interrupt */
  int have_halt, have_irq;
  /* The game has been seen waiting round a main loop */
  int loop_waiter;
  /* Key mode: the game reads the keyboard once an update, so a burst of
     reads marks the start of one (see decide_key_pacing()) */
  int key_paced, key_windows;
  int have_burst, window_scans, window_bursts;
  unsigned long long last_scan, last_burst;
  double burst_gaps[ UPDATE_HISTORY ];
  int burst_next, burst_count;
  libspectrum_dword last_halt_frame, last_irq_frame, irqs_seen;
} elastic;

/* The governor */
static struct {
  /* The work in each of the last GOV_PASSES passes (tstates, less any spent
     polling the keyboard) */
  double work[ GOV_PASSES ];
  int next, count;
  int have_pass;
  unsigned long long last_pass;
  libspectrum_dword last_pass_frame;
  unsigned long long poll;           /* this pass's keyboard polling time */
  unsigned long long beep;           /* ...and time playing the beeper */
  double boost;
  int resting;                       /* boost held back: see below */
  libspectrum_dword frame_len;       /* this frame's planned length, or 0 */
  /* Paced by bursts of keyboard reads instead of the loop (see
     decide_input_pacing()) */
  int input_paced, pace_windows;
} gov;

/* Keyboard and joystick reads */
static struct {
  int have_read;
  unsigned long long last_read;
  unsigned long long last_scan, gaps[ INPUT_GAPS ];
  int gap_next, gap_count;
  int window_bursts;
} input;

/* The beeper: when the speaker was last toggled */
static struct {
  int have;
  unsigned long long last;
} beeper;

/* Automatic choice between elastic frames and the governor */
static struct {
  int governor;
  int windows;
  /* With dynamic game speed off: the way of pacing the game (this choice,
     and gov.input_paced and elastic.key_paced) has been decided and is now
     fixed; and how many windows the main loop has been locked for until
     then */
  int fixed;
  int locked_windows;
  int fixed_rate;               /* the target rate when it was fixed */
} automode;

/* Trace output */
static FILE *elastic_trace = NULL, *loop_trace = NULL;
static int elastic_trace_checked = 0;

static struct {
  char pass[ WINDOW_FRAMES + 1 ], scrn[ WINDOW_FRAMES + 1 ];
  char irq[ WINDOW_FRAMES + 1 ], len[ WINDOW_FRAMES + 1 ];
  char keys[ WINDOW_FRAMES + 1 ];
  int frame_gov_passes, window_gov_passes;
  double window_boost;
  int frame_scans, window_scans;
  struct { libspectrum_word pc; int count; } places[ INPUT_PLACES ];
  libspectrum_dword last_screen_writes, last_irqs;
  double window_tstates, window_beep;
} trace;

static unsigned long long
now_tstates( void )
{
  return time_base + tstates;
}

static libspectrum_dword
frame_tstates( void )
{
  return machine_current->timings.tstates_per_frame;
}

static double
frames_per_second( void )
{
  return (double)machine_current->timings.processor_speed / frame_tstates();
}

/* The upper median of n values (n <= UPDATE_HISTORY) */
static double
median( const double *values, int n )
{
  double v[ UPDATE_HISTORY ], t;
  int i, k;

  for( i = 0; i < n; i++ ) {
    t = values[ i ];
    for( k = i; k > 0 && v[ k - 1 ] > t; k-- ) v[ k ] = v[ k - 1 ];
    v[ k ] = t;
  }
  return v[ n / 2 ];
}

/* On reset, start again from scratch */
static void
game_speed_reset( void )
{
  loop_detect_reset( &detector );
  memset( &mainloop, 0, sizeof( mainloop ) );
  memset( &elastic, 0, sizeof( elastic ) );
  elastic.irqs_seen = z80_interrupts_taken;
  memset( &gov, 0, sizeof( gov ) );
  gov.boost = 1.0;
  memset( &input, 0, sizeof( input ) );
  memset( &beeper, 0, sizeof( beeper ) );
  automode.governor = 1;
  automode.windows = 0;
  automode.fixed = automode.locked_windows = automode.fixed_rate = 0;
  memset( &trace, 0, sizeof( trace ) );
  trace.last_screen_writes = spectrum_screen_writes;
  trace.last_irqs = z80_interrupts_taken;
}

/* Switch *state to want once it's been wanted for this many windows
   running; returns non-zero if it switched */
static int
settle_after( int *state, int want, int *windows, int needed )
{
  if( want == *state ) { *windows = 0; return 0; }
  if( ++*windows < needed ) return 0;
  *state = want;
  *windows = 0;
  return 1;
}

static int
settle( int *state, int want, int *windows )
{
  return settle_after( state, want, windows, SETTLE_WINDOWS );
}

/* --- Settings ------------------------------------------------------------ */

/* Is the game kept under review as it runs? (See the top of this section) */
static int
dynamic( void )
{
  return settings_current.game_speed_dynamic;
}

/* The target frame rate, or 0 when game speed is off */
static int
target_rate( void )
{
  return settings_current.game_rate > 0 ? settings_current.game_rate : 0;
}

static int
use_governor( void )
{
  return target_rate() > 0 && automode.governor;
}

static int
use_elastic( void )
{
  return target_rate() > 0 && !use_governor();
}

/* Not while a recording plays back, a tape loads or the debugger runs */
static int
speed_allowed( void )
{
  return !rzx_playback && !tape_is_playing() &&
         debugger_mode == DEBUGGER_MODE_INACTIVE;
}

/* The fewest frames between updates, from the target rate */
static int
elastic_period( void )
{
  int period = (int)( frames_per_second() / target_rate() + 0.5 );

  return period < 1 ? 1 : period;
}

/* --- What the game is doing ---------------------------------------------- */

/* Has the game taken an interrupt in the last second? A game that runs with
   interrupts off can't be synced to them */
static int
interrupts_in_use( void )
{
  if( z80_interrupts_taken != elastic.irqs_seen ) {
    elastic.irqs_seen = z80_interrupts_taken;
    elastic.last_irq_frame = frames_since_reset;
    elastic.have_irq = 1;
  }
  return elastic.have_irq &&
         frames_since_reset - elastic.last_irq_frame <= 50;
}

/* Does the game wait for the interrupt: by HALTing, or in short passes
   round its main loop? (Not when the governor is paced by keyboard reads:
   that loop goes round in short passes mid-update too) */
static int
game_waits( void )
{
  return ( elastic.have_halt &&
           frames_since_reset - elastic.last_halt_frame <= 100 ) ||
         ( !gov.input_paced && ( mainloop.waits || mainloop.waits_last ) );
}

/* Elastic frames' loop mode: the main loop is going round now, and the game
   waits round it, so an update is one pass longer than a frame */
static int
elastic_loop_mode( void )
{
  return loop_detect_locked( &detector, NULL ) && mainloop.waiter &&
         mainloop.have_pass &&
         frames_since_reset - loop_detect_last_pass_frame( &detector ) <= 25;
}

/* Is the game mid-update: has the current pass lasted more than a frame? */
static int
game_busy( void )
{
  return now_tstates() - mainloop.last_pass > frame_tstates();
}

/* Has the current pass gone on far longer than an update usually takes
   (twice as long, or four frames until we know)? Then the game's doing
   something else (a death, a new level) that it may well time by itself, so
   stretching would only fast-forward it */
static int
update_overrun( void )
{
  double length, most;

  if( !dynamic() ) return 0;
  length = (double)( now_tstates() - mainloop.last_pass );
  most = mainloop.update_count >= 3 ?
                2 * median( mainloop.updates, mainloop.update_count ) :
                4.0 * frame_tstates();

  return length > most;
}

/* A keyboard scan has started. More than a frame after the last one, it
   starts a burst: in key mode, a new update */
static void
elastic_scan( unsigned long long now )
{
  unsigned long long last = elastic.last_scan;

  elastic.last_scan = now;
  elastic.window_scans++;
  if( elastic.have_burst && now - last <= frame_tstates() ) return;

  elastic.window_bursts++;
  if( elastic.have_burst ) {
    elastic.burst_gaps[ elastic.burst_next ] =
      (double)( now - elastic.last_burst );
    elastic.burst_next = ( elastic.burst_next + 1 ) % UPDATE_HISTORY;
    if( elastic.burst_count < UPDATE_HISTORY ) elastic.burst_count++;
  }
  elastic.last_burst = now;
  elastic.have_burst = 1;
}

/* Key mode: is the update since the last burst running far longer than
   usual (twice as long, or four frames until we know)? */
static int
key_update_overrun( void )
{
  double length, most;

  if( !dynamic() ) return 0;
  length = (double)( now_tstates() - elastic.last_burst );
  most = elastic.burst_count >= 3 ?
                2 * median( elastic.burst_gaps, elastic.burst_count ) :
                4.0 * frame_tstates();

  return length > most;
}

static void
cpu_wait_reset( void )
{
  elastic.wait_run = 0;
  elastic.last_writes = spectrum_cpu_writes;
}

/* Called at each check while stretching: is the CPU just waiting (a tight
   loop that writes nothing)? */
static int
cpu_waiting( void )
{
  libspectrum_word pc = z80.pc.w;
  /* writebyte() only counts while spectrum_loop_detect_active, which is
     set at the end of each frame: in the first frame with game speed on,
     we can't tell, so don't take it for waiting */
  int wrote = !spectrum_loop_detect_active ||
              spectrum_cpu_writes != elastic.last_writes;

  elastic.last_writes = spectrum_cpu_writes;

  if( wrote ) {
    elastic.wait_run = 0;
    return 0;
  }

  if( elastic.wait_run == 0 ) {
    elastic.wait_lo = elastic.wait_hi = pc;
  } else {
    if( pc < elastic.wait_lo ) elastic.wait_lo = pc;
    if( pc > elastic.wait_hi ) elastic.wait_hi = pc;
    if( elastic.wait_hi - elastic.wait_lo > ELASTIC_WAIT_SPAN ) {
      elastic.wait_lo = elastic.wait_hi = pc;
      elastic.wait_run = 0;
    }
  }

  return ++elastic.wait_run >= ELASTIC_WAIT_CHECKS;
}

/* --- The governor -------------------------------------------------------- */

static int
governor_active( void )
{
  return use_governor() && speed_allowed();
}

static double
frames_per_update( void )
{
  return frames_per_second() / target_rate();
}

/* Forget the passes so far (a new loop, or a new way of pacing) */
static void
governor_restart( void )
{
  gov.next = gov.count = 0;
  gov.have_pass = 0;
  gov.boost = 1.0;
  gov.resting = 0;
  gov.last_pass_frame = frames_since_reset;
}

/* One update has finished: a pass round the main loop, or a burst of
   keyboard reads when paced by them */
static void
governor_pass( void )
{
  unsigned long long now = now_tstates();

  trace.frame_gov_passes++;
  trace.window_gov_passes++;

  if( gov.have_pass ) {
    double length = (double)( now - gov.last_pass );
    double poll = (double)gov.poll, beep = (double)gov.beep;

    /* A pass spent mostly polling the keyboard is the game waiting for the
       player (standing still in a 3D game, say), and one that ran so long
       the boost was held back (see governor_next_frame_length()) is
       unknown: neither says how hard the game works, so leave them out,
       keeping the boost as it was. Otherwise count the pass, less its
       polling and beeping.

       A pass spent mostly playing the beeper is a tune (on a title screen,
       say), timed by the CPU: play it at its own speed, and start the
       average again afterwards.

       Without dynamic game speed, none of these change the boost: they're
       just left out of the average */
    if( beep * 2 > length ) {
      if( dynamic() ) {
        gov.next = gov.count = 0;
        gov.boost = 1.0;
      }
    } else if( !gov.resting && ( poll + beep ) * 2 < length ) {
      double work = length - poll - beep;
      /* A pass more than three times as long as usual is something else
         (a new room being drawn): counting it would boost the next few
         updates far too much. It's the start of a new scene, though, so
         start the average again from the passes after it, keeping the
         boost as it is till then */
      if( gov.count >= 4 && work > 3 * median( gov.work, gov.count ) ) {
        if( dynamic() ) gov.next = gov.count = 0;
      } else {
        gov.work[ gov.next ] = work;
        gov.next = ( gov.next + 1 ) % GOV_PASSES;
        if( gov.count < GOV_PASSES ) gov.count++;
      }
    }
  }
  gov.poll = gov.beep = 0;
  gov.resting = 0;

  /* Feed forward: boost by the average work over the time an update should
     take. A loop going round more than twice as fast as the target is left
     alone, as it's probably not the game's main loop (a menu, say) */
  if( gov.count >= 2 && governor_active() ) {
    double work = 0, wanted;
    int i;
    for( i = 0; i < gov.count; i++ ) work += gov.work[ i ];
    work /= gov.count;
    wanted = work / ( frames_per_update() * frame_tstates() );
    if( wanted < 0.5 ) wanted = 1;
    else if( wanted < GOV_MIN_BOOST ) wanted = GOV_MIN_BOOST;
    if( wanted > GOV_MAX_BOOST ) wanted = GOV_MAX_BOOST;
    gov.boost = wanted;
  }

  gov.last_pass = now;
  gov.have_pass = 1;
  gov.last_pass_frame = frames_since_reset;
}

/* Called as each frame ends: how long should the next frame be? (0 for
   normal.) Longer frames give the game more CPU time per 50th of a second,
   shorter ones less; the interrupt still comes 50 times a second, so music
   and timers keep their speed. (If the CPU HALTs before a longer frame's
   planned end, the frame ends there: the game is waiting for the interrupt.
   Its sound was fitted to the planned length, so it's bunched a little
   towards the start of that one frame; nothing is lost.) */
static libspectrum_dword
governor_next_frame_length( libspectrum_dword limit )
{
  double idle, elapsed, len;

  if( !loop_detect_locked( &detector, NULL ) || !governor_active() ) {
    gov.boost = 1.0;
    return 0;
  }

  /* If no update has finished for a while, the game may be doing something
     else (a screen change, say): don't keep boosting that, but hold on to
     what we know, as it'll most likely be back (and it's the same game).
     "A while" is measured in the game's own work, not frames, and not
     counting time spent waiting for a key or playing the beeper: three times the longest update
     the governor could still bring up to the target at full boost. A game
     that's just slow (a 3D game in a busy room) keeps its boost; one that
     has left the loop is let go within a few boosted frames */
  idle = 3 * GOV_MAX_BOOST * frames_per_update() * frame_tstates();
  elapsed = gov.have_pass ?
            (double)( now_tstates() - gov.last_pass ) - (double)gov.poll -
              (double)gov.beep :
            (double)( frames_since_reset - gov.last_pass_frame ) *
              frame_tstates();
  if( elapsed > idle && dynamic() ) gov.resting = 1;

  if( gov.resting || ( gov.boost > 0.98 && gov.boost < 1.02 ) ) return 0;

  len = frame_tstates() * gov.boost;
  if( len > limit ) len = limit;
  return (libspectrum_dword)len;
}

/* --- The main loop ------------------------------------------------------- */

/* The detector has locked onto a new main loop */
static void
mainloop_locked( void )
{
  mainloop.have_pass = 0;
  mainloop.waiter = 0;
  mainloop.update_next = mainloop.update_count = 0;

  /* Without dynamic game speed, keep the boost (and the way the governor is
     paced, once that's fixed) until the new loop's passes say otherwise */
  if( !automode.fixed ) gov.input_paced = gov.pace_windows = 0;
  if( dynamic() ) {
    governor_restart();
  } else {
    double boost = gov.boost;
    governor_restart();
    gov.boost = boost;
  }
}

/* The main loop has gone round once */
static void
mainloop_pass( void )
{
  unsigned long long now = now_tstates();

  if( mainloop.have_pass ) {
    unsigned long long length = now - mainloop.last_pass;
    /* A short pass is the game waiting round its loop; a long one was an
       update, which has just finished */
    if( length < frame_tstates() ) {
      mainloop.window_short++;
    } else if( length > frame_tstates() ) {
      elastic.busy_frames = 0;
      mainloop.updates[ mainloop.update_next ] = (double)length;
      mainloop.update_next = ( mainloop.update_next + 1 ) % UPDATE_HISTORY;
      if( mainloop.update_count < UPDATE_HISTORY ) mainloop.update_count++;
    }
  }
  mainloop.frame_passes++;
  mainloop.last_pass = now;
  mainloop.have_pass = 1;

  if( !gov.input_paced ) governor_pass();
}

/* The detector has moved the lock back to a main loop it held before,
   which has just gone round */
static void
mainloop_back( void )
{
  struct loop_detect_loop loop;

  loop_detect_locked( &detector, &loop );
  mainloop_locked();
  if( loop_trace )
    fprintf( loop_trace, "%lu back to known loop %04x-%04x sp=%04x\n",
             (unsigned long)frames_since_reset, loop.to, loop.from,
             (unsigned)loop.sp );
  mainloop_pass();
}

/* --- The CPU hooks ------------------------------------------------------- */

/* A CALL, RST or interrupt has pushed onto the stack: evidence of where the
   real stack is */
void
spectrum_loop_call( libspectrum_word sp )
{
  loop_detect_call( &detector, sp );
}

/* A backward jump has been taken: the loop detector looks for the main loop
   among these (see loop_detect.c), and says when it goes round */
void
spectrum_loop_jump( libspectrum_word from, libspectrum_word to )
{
  switch( loop_detect_jump( &detector, from, to, z80.sp.w,
                            frames_since_reset ) ) {
  case LOOP_DETECT_PASS: mainloop_pass(); break;
  case LOOP_DETECT_BACK: mainloop_back(); break;
  case LOOP_DETECT_NONE: break;
  }
}

/* A keyboard scan (one, or several reads close together) has started.

   Some games' only top-level loop isn't their frame: it goes round many
   times a frame, even mid-update (a task dispatcher: Out Run on the 128K).
   There the game's frame shows up as a burst of scans every few frames, so
   the governor can be paced by those instead. A game may scan more than
   once a frame of its own (keys then joystick), so we keep the recent gaps
   between scans: if they fall into short and long ones, a long gap starts a
   new burst; if they're all alike, every scan does */
static void
input_scan( unsigned long long now )
{
  unsigned long long gap = now - input.last_scan;
  unsigned long long lo = 0, hi = 0;
  int i, burst;

  input.last_scan = now;

  /* A gap of two seconds or more is a pause, not part of the game's rhythm */
  if( !input.have_read || gap > 100ULL * frame_tstates() ) {
    burst = 1;
  } else {
    input.gaps[ input.gap_next ] = gap;
    input.gap_next = ( input.gap_next + 1 ) % INPUT_GAPS;
    if( input.gap_count < INPUT_GAPS ) input.gap_count++;

    for( i = 0; i < input.gap_count; i++ ) {
      if( i == 0 || input.gaps[ i ] < lo ) lo = input.gaps[ i ];
      if( i == 0 || input.gaps[ i ] > hi ) hi = input.gaps[ i ];
    }
    /* Split at the geometric mean of the shortest and longest gaps */
    burst = !( input.gap_count >= 4 && hi >= 2 * lo ) || gap * gap > lo * hi;
  }

  if( !burst ) return;
  input.window_bursts++;
  if( loop_detect_locked( &detector, NULL ) && gov.input_paced )
    governor_pass();
}

/* The CPU has read a port */
void
spectrum_input_read( libspectrum_word port )
{
  unsigned long long now = now_tstates();
  libspectrum_word pc = z80.pc.w;
  int i, least = 0;

  /* Keyboard (A0 low) and Kempston joystick only */
  if( ( port & 0x0001 ) && ( port & 0x00ff ) != 0x1f ) return;

  /* Reads in quick succession are one scan, or the game polling: the
     governor doesn't count polling time as work */
  if( input.have_read && now - input.last_read < INPUT_SCAN_GAP ) {
    gov.poll += now - input.last_read;
    input.last_read = now;
    return;
  }

  input_scan( now );
  input.last_read = now;
  input.have_read = 1;
  if( elastic.stretching ) elastic.stretch_scans++;
  elastic_scan( now );

  /* For the trace: how many scans, and from where */
  trace.frame_scans++;
  trace.window_scans++;
  for( i = 0; i < INPUT_PLACES; i++ ) {
    if( trace.places[ i ].count && trace.places[ i ].pc == pc ) {
      trace.places[ i ].count++;
      return;
    }
    if( trace.places[ i ].count < trace.places[ least ].count ) least = i;
  }
  trace.places[ least ].pc = pc;
  trace.places[ least ].count = 1;
}

/* The CPU has toggled the speaker. Time spent playing tones isn't work the
   game needs speeding up for: a tune is timed by the CPU, so speeding it up
   just plays it faster (and higher) */
void
spectrum_beeper_toggle( void )
{
  unsigned long long now = now_tstates();

  if( beeper.have && now - beeper.last < BEEPER_TONE_GAP ) {
    unsigned long long gap = now - beeper.last;
    gov.beep += gap;
    elastic.frame_beep += gap;
    trace.window_beep += gap;
  }
  beeper.last = now;
  beeper.have = 1;
}

/* --- Once a window: the decisions ---------------------------------------- */

/* Should the governor be paced by bursts of keyboard reads? Yes if the
   main loop went round at least twice in every frame (so it isn't the
   game's frame), and the reads came in bursts well apart */
static void
decide_input_pacing( const struct loop_detect_window *w )
{
  int want = loop_detect_locked( &detector, NULL ) &&
             mainloop.window_sparse == 0 &&
             input.window_bursts >= 2 &&
             input.window_bursts * 2 <= w->frames &&
             input.window_bursts * 8 <= w->passes;

  if( settle( &gov.input_paced, want, &gov.pace_windows ) ) {
    governor_restart();
    if( loop_trace )
      fprintf( loop_trace, "%lu governor now paced by %s\n",
               (unsigned long)frames_since_reset,
               want ? "keyboard reads" : "the loop" );
  }
}

/* Elastic frames' key mode: does the game read the keyboard in bursts (a
   scan or a few close together), at least 5 a second and at least two
   frames apart on average? Then each burst starts an update (most games
   read the keys once an update, at the start) */
static void
decide_key_pacing( const struct loop_detect_window *w )
{
  int want = elastic.window_bursts >= 5 &&
             elastic.window_bursts * 2 <= w->frames &&
             elastic.window_scans <= 3 * elastic.window_bursts;

  elastic.window_scans = elastic.window_bursts = 0;

  if( settle( &elastic.key_paced, want, &elastic.key_windows ) &&
      loop_trace )
    fprintf( loop_trace, "%lu elastic frames now paced by %s\n",
             (unsigned long)frames_since_reset,
             want ? "keyboard reads" : "the game's loop" );
}

/* Does the game wait round its main loop? Yes if at least a quarter of its
   passes were short: a game that waits makes many, while one that only
   skips work now and then (a 3D game with nothing to redraw) makes the odd
   one */
static void
decide_waits( const struct loop_detect_window *w )
{
  mainloop.waits_last = mainloop.waits;
  mainloop.waits = mainloop.window_short >= 2 &&
                   mainloop.window_short * 4 >= w->passes;
  if( mainloop.waits ) mainloop.waiter = elastic.loop_waiter = 1;
}

/* Automatic mode: a game that takes interrupts and waits for them is synced
   to them, so elastic frames suits it; anything else gets the governor */
static void
decide_mode( void )
{
  int governor = !interrupts_in_use() || !game_waits();
  int needed = !automode.governor && elastic.key_paced && interrupts_in_use() ?
               KEY_MODE_SETTLE_WINDOWS : SETTLE_WINDOWS;

  settle_after( &automode.governor, governor, &automode.windows, needed );
}

static void
trace_window( const struct loop_detect_window *w )
{
  double per_second = frames_per_second() / w->frames;
  struct loop_detect_loop lock;
  int locked = loop_detect_locked( &detector, &lock );
  int c, best = 0;

  if( !loop_trace ) return;

  if( !w->nbest ) {
    fprintf( loop_trace, "%lu none halted=%d/%d\n",
             (unsigned long)frames_since_reset, w->halted, w->frames );
    return;
  }

  fprintf( loop_trace, "%lu loop %04x-%04x %5.1f/s sp=%04x %s halted=%d/%d"
           " cands=%d |",
           (unsigned long)frames_since_reset, w->best[ 0 ].to,
           w->best[ 0 ].from, w->best[ 0 ].count * per_second,
           (unsigned)w->sp, w->same ? "same" : "NEW ",
           w->halted, w->frames, w->ncand );
  for( c = 1; c < w->nbest; c++ )
    fprintf( loop_trace, " %04x-%04x %.1f/s", w->best[ c ].to,
             w->best[ c ].from, w->best[ c ].count * per_second );
  if( target_rate() ) {
    fprintf( loop_trace, " || auto: %s%s%s",
             use_governor() ? "governor" : "elastic frames",
             !use_governor() && elastic.key_paced ? " (by keys)" : "",
             automode.fixed ? " (fixed)" : "" );
    if( use_governor() && locked )
      fprintf( loop_trace, " || gov %04x-%04x%s target %d/s got %.1f/s"
               " boost %.2f", lock.to, lock.from,
               gov.input_paced ? " (by keys)" : "", target_rate(),
               trace.window_gov_passes * per_second,
               trace.window_boost / w->frames );
    else if( use_governor() )
      fprintf( loop_trace, " || gov not locked yet" );
  }
  fprintf( loop_trace, "\n" );

  trace.pass[ w->frames ] = trace.scrn[ w->frames ] = '\0';
  trace.irq[ w->frames ] = trace.len[ w->frames ] = '\0';
  trace.keys[ w->frames ] = '\0';
  fprintf( loop_trace, "    pass %s\n    scrn %s\n    irq  %s\n"
           "    len  %s\n    keys %s", trace.pass, trace.scrn, trace.irq,
           trace.len, trace.keys );
  for( c = 1; c < INPUT_PLACES; c++ )
    if( trace.places[ c ].count > trace.places[ best ].count ) best = c;
  if( trace.places[ best ].count )
    fprintf( loop_trace, "  %.1f scans/s, most from %04x (%d)",
             trace.window_scans * per_second, trace.places[ best ].pc,
             trace.places[ best ].count );
  fprintf( loop_trace, "\n" );
  if( locked )
    fprintf( loop_trace, "    lock %04x-%04x sp=%04x: short passes %d/%d%s,"
             " beeper %.0f%%\n",
             lock.to, lock.from, (unsigned)lock.sp,
             mainloop.window_short, w->passes,
             mainloop.waits ? " (waits)" : "",
             trace.window_tstates ?
               100 * trace.window_beep / trace.window_tstates : 0.0 );
}

/* A loop detector window has ended: decide how to pace the game */
static void
window_end( const struct loop_detect_window *w )
{
  if( w->lock_moved ) mainloop_locked();

  /* Without dynamic game speed, the way of pacing the game is fixed once
     the main loop has been locked long enough for it to be decided, with no
     change pending. A new target rate (or turning dynamic back on) starts
     the decision again */
  if( dynamic() ||
      ( automode.fixed && target_rate() != automode.fixed_rate ) )
    automode.fixed = automode.locked_windows = 0;

  if( automode.fixed ) {
    elastic.window_scans = elastic.window_bursts = 0;
    decide_waits( w );
  } else {
    decide_input_pacing( w );
    decide_key_pacing( w );
    decide_waits( w );
    if( target_rate() ) decide_mode();
  }

  if( !dynamic() && !automode.fixed && loop_detect_locked( &detector, NULL ) &&
      ++automode.locked_windows >= KEY_MODE_SETTLE_WINDOWS &&
      !automode.windows && !gov.pace_windows && !elastic.key_windows ) {
    automode.fixed = 1;
    automode.fixed_rate = target_rate();
    if( loop_trace )
      fprintf( loop_trace, "%lu way of pacing now fixed: %s\n",
               (unsigned long)frames_since_reset,
               use_governor() ?
                 ( gov.input_paced ? "governor, by keyboard reads" :
                                     "governor, by the loop" ) :
                 ( elastic.key_paced ? "elastic frames, by keyboard reads" :
                                       "elastic frames" ) );
  }

  /* With the way of pacing fixed, the detector holds on to the main loop
     through pauses (a new room being drawn) */
  loop_detect_hold( &detector, automode.fixed );

  trace_window( w );

  /* Start the next window */
  mainloop.window_short = mainloop.window_sparse = 0;
  input.window_bursts = 0;
  trace.window_gov_passes = trace.window_scans = 0;
  trace.window_boost = trace.window_tstates = trace.window_beep = 0;
  memset( trace.places, 0, sizeof( trace.places ) );
}

/* --- Each frame end ------------------------------------------------------ */

static void
elastic_log( char how, libspectrum_dword stretch )
{
  if( !elastic_trace_checked ) {
    const char *name = getenv( "FUSE_ELASTIC_TRACE" );
    elastic_trace_checked = 1;
    if( name && *name ) {
      elastic_trace = fopen( name, "w" );
      if( elastic_trace ) {
        setvbuf( elastic_trace, NULL, _IOLBF, 0 );
        fprintf( elastic_trace,
                 "# frame how stretch pc halted iff1 suspended\n"
                 "# how: - normal, H halt, W wait loop, P back round the "
                 "main loop, L limit, K reading the keys again, B playing the"
                 " beeper, G governor, x not allowed, d interrupts off\n" );
      }
    }
  }
  if( !elastic_trace ) return;

  fprintf( elastic_trace, "%lu %c %lu %04x %d %d %d\n",
           (unsigned long)frames_since_reset, how, (unsigned long)stretch,
           (unsigned)z80.pc.w, z80.halted, z80.iff1, elastic.suspended );
}

/* The safety net, for games misjudged as syncing (they time themselves with
   delay loops, so stretching just speeds them up): if frames keep hitting
   the stretch limit, stop stretching until the game is seen HALTing */
static void
safety_net( int halted, int hit_limit )
{
  if( !use_elastic() || !dynamic() ) {
    elastic.suspended = elastic.misses = 0;
    return;
  }

  if( elastic.suspended ) {
    unsigned h, n = 0;
    elastic.halt_history =
      ( ( elastic.halt_history << 1 ) | !!halted ) & 0x3ff;
    for( h = elastic.halt_history; h; h >>= 1 ) n += h & 1;
    if( n >= ELASTIC_RESUME_AFTER )
      elastic.suspended = elastic.misses = 0;
    return;
  }

  if( hit_limit ) {
    if( ++elastic.misses >= ELASTIC_SUSPEND_AFTER ) {
      elastic.suspended = 1;
      elastic.halt_history = 0;
    }
  } else if( halted ) {
    elastic.misses = 0;
  }
}

/* Per-frame records for the loop detector and the trace */
static void
loop_frame_ended( int halted, libspectrum_dword length )
{
  struct loop_detect_window window;
  int i = loop_detect_window_frame( &detector );

  if( i < WINDOW_FRAMES ) {
    libspectrum_dword scr = spectrum_screen_writes - trace.last_screen_writes;
    libspectrum_dword irq = z80_interrupts_taken - trace.last_irqs;
    double r = (double)length / frame_tstates();
    int p = trace.frame_gov_passes, k = trace.frame_scans;

    trace.pass[ i ] = p > 9 ? '+' : '0' + p;
    /* Screen writes in units of 768 bytes (a third of the pixels is 2048,
       the whole screen with attributes 6912) */
    trace.scrn[ i ] = scr == 0 ? '.' : scr > 9 * 768 ? '+' :
                      '0' + ( scr + 767 ) / 768;
    trace.irq[ i ] = irq ? 'i' : '-';
    trace.keys[ i ] = k == 0 ? '.' : k > 9 ? '+' : '0' + k;
    trace.len[ i ] = r < 0.99 ? 's' : r < 1.01 ? '.' : r < 1.5 ? '+' :
                     r < 9.5 ? '0' + (int)( r + 0.5 ) : '*';
  }
  trace.last_screen_writes = spectrum_screen_writes;
  trace.last_irqs = z80_interrupts_taken;
  trace.frame_gov_passes = trace.frame_scans = 0;
  trace.window_tstates += length;
  trace.window_boost += gov.frame_len ?
    (double)gov.frame_len / frame_tstates() : 1.0;

  if( mainloop.frame_passes < 2 ) mainloop.window_sparse++;
  mainloop.frame_passes = 0;

  if( loop_detect_frame_end( &detector, halted, frames_since_reset,
                             &window ) )
    window_end( &window );
}

static void
loop_detect_init( void )
{
  const char *name = getenv( "FUSE_LOOP_TRACE" );

  if( !name || !*name ) return;

  loop_trace = fopen( name, "w" );
  if( !loop_trace ) return;

  setvbuf( loop_trace, NULL, _IOLBF, 0 );
  fprintf( loop_trace,
           "# frame loop <start>-<jump back from> <rate> sp=<stack at that "
           "level> same|NEW halted=<frames ending in HALT>/<frames>"
           " cands=<top-level loops> | <next best two>"
           " || <governor: loop, target, rate achieved, average boost>\n"
           "# then frame by frame: pass = governor passes, scrn = screen"
           " bytes written (each digit 768 bytes, . none, + over 6912),"
           " irq = i if an interrupt was taken, len = frame length"
           " (. normal, + a little longer, 2-9 that many frames, * more,"
           " s shorter), keys = keyboard/joystick scans (. none)\n" );
}

int
spectrum_frame_stretching( void )
{
  return elastic.stretching;
}

libspectrum_dword
spectrum_frame_governed_length( void )
{
  return gov.frame_len;
}

/* Game speed state in savestates.

   None of the game speed state is part of the emulated machine, so
   snapshots don't carry it, and loading one resets it (spectrum_reset()).
   A frontend that loads a state every frame or so - rewind, run-ahead,
   netplay, as libretro frontends do - would then never let the loop
   detector see enough frames to act. These let the frontend carry the
   state alongside the snapshot and put it back after loading it.

   The state is this build's memory layout of the structures above (they
   hold no pointers), along with the counters their times and frame numbers
   are measured against. A state from a different build is told apart by
   its version and size, and ignored.

   The loop detector, the main loop and automatic mode are kept in the
   layout they had in 1.10.1-smooth.1, before the loop detector became a
   module of its own (loop_detect.c), so that states move freely between
   that release and this one. */

#define GAME_SPEED_STATE_VERSION 2

/* Version 2's loop detector, main loop and automatic mode */
struct game_speed_state_detect {
  struct loop_detect_jump table[ LOOP_DETECT_TABLE_SIZE ];
  int used;
  int frames, halted, halted_last;
  libspectrum_word last_to, last_from, last_sp;
  libspectrum_word call_top, call_top_last;
  int have_call_top, have_call_top_last;
};

struct game_speed_state_mainloop {
  int locked;
  libspectrum_word from, to, sp;
  struct { int used; libspectrum_word from, to, sp; }
    known[ LOOP_DETECT_KNOWN_LOOPS ];
  int known_next;
  int have_pass;
  unsigned long long last_pass;
  libspectrum_dword last_pass_frame;
  int frame_passes;
  int window_passes, window_short;
  int window_sparse;
  int waits, waits_last, waiter;
  double updates[ UPDATE_HISTORY ];
  int update_next, update_count;
};

struct game_speed_state_automode {
  int governor;
  int windows;
  int fixed;
  int locked_windows;
  int fixed_rate;
  int stopped_windows;
};

struct game_speed_state {
  libspectrum_dword version, size;
  unsigned long long time_base;
  libspectrum_dword frames_since_reset;
  libspectrum_dword cpu_writes, screen_writes, interrupts_taken;
  int loop_detect_active;
  struct game_speed_state_detect detect;
  struct game_speed_state_mainloop mainloop;
  __typeof__( elastic ) elastic;
  __typeof__( gov ) gov;
  __typeof__( input ) input;
  __typeof__( beeper ) beeper;
  struct game_speed_state_automode automode;
  __typeof__( trace ) trace;
};

/* The detector, main loop and automatic mode into version 2's layout */
static void
game_speed_state_put( struct game_speed_state *state )
{
  struct game_speed_state_detect *sd = &state->detect;
  struct game_speed_state_mainloop *sm = &state->mainloop;
  const struct loop_detector *d = &detector;
  int i;

  memcpy( sd->table, d->table, sizeof( sd->table ) );
  sd->used = d->used;
  sd->frames = d->frames;
  sd->halted = d->halted;
  sd->halted_last = d->halted_last;
  sd->last_to = d->last_to;
  sd->last_from = d->last_from;
  sd->last_sp = d->last_sp;
  sd->call_top = d->call_top;
  sd->call_top_last = d->call_top_last;
  sd->have_call_top = d->have_call_top;
  sd->have_call_top_last = d->have_call_top_last;

  sm->locked = d->locked;
  sm->from = d->from;
  sm->to = d->to;
  sm->sp = d->sp;
  for( i = 0; i < LOOP_DETECT_KNOWN_LOOPS; i++ ) {
    sm->known[ i ].used = d->known[ i ].used;
    sm->known[ i ].from = d->known[ i ].from;
    sm->known[ i ].to = d->known[ i ].to;
    sm->known[ i ].sp = d->known[ i ].sp;
  }
  sm->known_next = d->known_next;
  sm->have_pass = mainloop.have_pass;
  sm->last_pass = mainloop.last_pass;
  sm->last_pass_frame = d->last_pass_frame;
  sm->frame_passes = mainloop.frame_passes;
  sm->window_passes = d->window_passes;
  sm->window_short = mainloop.window_short;
  sm->window_sparse = mainloop.window_sparse;
  sm->waits = mainloop.waits;
  sm->waits_last = mainloop.waits_last;
  sm->waiter = mainloop.waiter;
  memcpy( sm->updates, mainloop.updates, sizeof( sm->updates ) );
  sm->update_next = mainloop.update_next;
  sm->update_count = mainloop.update_count;

  state->automode.governor = automode.governor;
  state->automode.windows = automode.windows;
  state->automode.fixed = automode.fixed;
  state->automode.locked_windows = automode.locked_windows;
  state->automode.fixed_rate = automode.fixed_rate;
  state->automode.stopped_windows = d->stopped_windows;
}

/* ...and back */
static void
game_speed_state_get( const struct game_speed_state *state )
{
  const struct game_speed_state_detect *sd = &state->detect;
  const struct game_speed_state_mainloop *sm = &state->mainloop;
  struct loop_detector *d = &detector;
  int i;

  memcpy( d->table, sd->table, sizeof( d->table ) );
  d->used = sd->used;
  d->frames = sd->frames;
  d->halted = sd->halted;
  d->halted_last = sd->halted_last;
  d->last_to = sd->last_to;
  d->last_from = sd->last_from;
  d->last_sp = sd->last_sp;
  d->call_top = sd->call_top;
  d->call_top_last = sd->call_top_last;
  d->have_call_top = sd->have_call_top;
  d->have_call_top_last = sd->have_call_top_last;

  d->locked = sm->locked;
  d->from = sm->from;
  d->to = sm->to;
  d->sp = sm->sp;
  for( i = 0; i < LOOP_DETECT_KNOWN_LOOPS; i++ ) {
    d->known[ i ].used = sm->known[ i ].used;
    d->known[ i ].from = sm->known[ i ].from;
    d->known[ i ].to = sm->known[ i ].to;
    d->known[ i ].sp = sm->known[ i ].sp;
  }
  d->known_next = sm->known_next;
  mainloop.have_pass = sm->have_pass;
  mainloop.last_pass = sm->last_pass;
  d->last_pass_frame = sm->last_pass_frame;
  mainloop.frame_passes = sm->frame_passes;
  d->window_passes = sm->window_passes;
  mainloop.window_short = sm->window_short;
  mainloop.window_sparse = sm->window_sparse;
  mainloop.waits = sm->waits;
  mainloop.waits_last = sm->waits_last;
  mainloop.waiter = sm->waiter;
  memcpy( mainloop.updates, sm->updates, sizeof( mainloop.updates ) );
  mainloop.update_next = sm->update_next;
  mainloop.update_count = sm->update_count;

  automode.governor = state->automode.governor;
  automode.windows = state->automode.windows;
  automode.fixed = state->automode.fixed;
  automode.locked_windows = state->automode.locked_windows;
  automode.fixed_rate = state->automode.fixed_rate;
  d->stopped_windows = state->automode.stopped_windows;
  d->hold = automode.fixed;
}

size_t
spectrum_game_speed_state_size( void )
{
  return sizeof( struct game_speed_state );
}

void
spectrum_game_speed_state_save( void *buffer )
{
  struct game_speed_state state;

  memset( &state, 0, sizeof( state ) );
  state.version = GAME_SPEED_STATE_VERSION;
  state.size = sizeof( state );
  state.time_base = time_base;
  state.frames_since_reset = frames_since_reset;
  state.cpu_writes = spectrum_cpu_writes;
  state.screen_writes = spectrum_screen_writes;
  state.interrupts_taken = z80_interrupts_taken;
  state.loop_detect_active = spectrum_loop_detect_active;
  game_speed_state_put( &state );
  state.elastic = elastic;
  state.gov = gov;
  state.input = input;
  state.beeper = beeper;
  state.trace = trace;

  /* The buffer is somewhere inside the frontend's state, with no particular
     alignment */
  memcpy( buffer, &state, sizeof( state ) );
}

/* Call straight after loading the snapshot the state was saved with.
   Returns non-zero (and changes nothing) if it isn't this build's */
int
spectrum_game_speed_state_restore( const void *buffer, size_t length )
{
  struct game_speed_state state;

  if( length != sizeof( state ) ) return 1;
  memcpy( &state, buffer, sizeof( state ) );
  if( state.version != GAME_SPEED_STATE_VERSION ||
      state.size != sizeof( state ) ) return 1;

  time_base = state.time_base;
  frames_since_reset = state.frames_since_reset;
  spectrum_cpu_writes = state.cpu_writes;
  spectrum_screen_writes = state.screen_writes;
  z80_interrupts_taken = state.interrupts_taken;
  spectrum_loop_detect_active = state.loop_detect_active;
  game_speed_state_get( &state );
  elastic = state.elastic;
  gov = state.gov;
  input = state.input;
  beeper = state.beeper;
  trace = state.trace;

  /* States are saved between frames, so nothing is being stretched; but a
     frame the governor is shortening ends early, and the snapshot load
     scheduled this frame's end at the normal place */
  elastic.stretching = 0;
  if( !rzx_playback && gov.frame_len &&
      gov.frame_len < machine_current->timings.tstates_per_frame &&
      tstates < gov.frame_len ) {
    event_remove_type( spectrum_frame_event );
    event_add( gov.frame_len, spectrum_frame_event );
  }

  return 0;
}

/* Has the game spent most of this frame playing the beeper? That's a tune,
   timed by the CPU: stretching would only speed it up */
static int
beeper_playing( libspectrum_dword now )
{
  if( !dynamic() ) return 0;
  return elastic.frame_beep * 4 > (unsigned long long)now * 3;
}

/* What happens at a frame end */
struct frame_end {
  char how;          /* for the trace: see elastic_log() */
  int waiting;       /* the game's waiting (keeps the safety net out of it) */
  int loop_mode;     /* elastic frames' loop mode */
  int hit_limit;     /* stretched as far as allowed */
};

/* The frame should end now: should it be put off? */
static int
frame_keep_running( libspectrum_dword now, struct frame_end *end )
{
  libspectrum_dword frame = frame_tstates();
  libspectrum_dword limit = frame * ( 1 + ELASTIC_MAX_EXTRA_FRAMES );
  libspectrum_dword halt_limit = frame * ( 1 + ELASTIC_MAX_EXTRA_FRAMES_HALT );
  int stretched = now > frame;

  /* Never run far enough to go off the end of the contention tables */
  if( limit > ULA_CONTENTION_SIZE - frame ) limit = ULA_CONTENTION_SIZE - frame;
  if( halt_limit > limit ) halt_limit = limit;

  end->how = '-';
  end->waiting = end->loop_mode = end->hit_limit = 0;

  /* Governed frame: run to its planned length, unless the CPU HALTs (then
     it's waiting for the interrupt, and stretching would just make it wait
     longer) */
  if( gov.frame_len ) {
    if( !z80.halted && now < gov.frame_len && now < limit ) return 1;
    end->how = 'G';
    return 0;
  }

  if( !use_elastic() ) return 0;

  if( !interrupts_in_use() ) {
    end->how = 'd';
    end->waiting = 1;
    return 0;
  }

  /* Key mode: once an update (from its burst of keyboard reads) has run
     nearly as long as it should take, hold the interrupt until the game
     reads the keys for the next one, or HALTs or waits for the interrupt,
     or the update runs far longer than usual */
  if( speed_allowed() && elastic.key_paced && elastic.have_burst ) {
    double since = (double)( now_tstates() - elastic.last_burst );

    end->waiting = 1;
    if( !elastic.stretching ) cpu_wait_reset();

    if( z80.halted ) {
      end->how = stretched ? 'H' : '-';
    } else if( elastic.stretching && cpu_waiting() ) {
      end->how = 'W';
    } else if( elastic.stretch_scans ) {
      end->how = 'K';
    } else if( since >= ( elastic_period() - 0.5 ) * frame &&
               now < limit && !key_update_overrun() ) {
      if( !beeper_playing( now ) ) return 1;
      end->how = 'B';
    } else {
      end->how = elastic.stretching ? 'L' : '-';
    }
    return 0;
  }

  /* Loop mode: we know the loop this game waits round, so hold the
     interrupt while it's in the middle of an update (a pass longer than a
     frame), until it gets back round */
  if( speed_allowed() && elastic_loop_mode() ) {
    end->waiting = end->loop_mode = 1;
    if( !elastic.stretching ) cpu_wait_reset();

    if( z80.halted ) {
      end->how = stretched ? 'H' : '-';
    } else if( elastic.stretching && cpu_waiting() ) {
      end->how = 'W';         /* in a small polling loop: waiting for us */
    } else if( elastic.stretch_scans ) {
      end->how = 'K';         /* reading the keys again: a new update */
    } else if( game_busy() &&
               ( elastic.stretching ||
                 elastic.busy_frames >= elastic_period() ) &&
               now < limit && !update_overrun() ) {
      if( !beeper_playing( now ) ) return 1;
      end->how = 'B';         /* playing a tune */
    } else {
      end->how = game_busy() && elastic.stretching ? 'L' :
                 stretched ? 'P' : '-';
    }
    return 0;
  }

  /* A game that waits round its main loop, but isn't going round it now
     (between levels, say, or we've lost track of it), is left alone unless
     it's HALTing: HALT mode would only fast-forward whatever it's doing */
  if( elastic.loop_waiter &&
      loop_detect_halted( &detector, 0 ) < ELASTIC_HALTING &&
      loop_detect_halted( &detector, 1 ) < ELASTIC_HALTING ) return 0;

  /* HALT mode: run on until the game HALTs or waits */
  if( !speed_allowed() || elastic.suspended ) {
    end->how = 'x';
    return 0;
  }

  if( z80.halted ) {
    end->how = stretched ? 'H' : '-';
    return 0;
  }

  /* This update hasn't used up its period yet: let the interrupt go */
  if( !elastic.stretching && elastic.busy_frames < elastic_period() - 1 )
    return 0;

  if( !elastic.stretching ) cpu_wait_reset();
  end->waiting = elastic.stretching && cpu_waiting();
  if( end->waiting ) {
    end->how = 'W';
    return 0;
  }

  if( elastic.stretch_scans ) {
    end->how = 'K';
    return 0;
  }

  if( beeper_playing( now ) ) {
    end->how = 'B';
    return 0;
  }

  if( now < halt_limit ) return 1;

  end->how = 'L';
  end->hit_limit = 1;
  return 0;
}

static void
spectrum_frame_event_fn( libspectrum_dword last_tstates, int type,
			 void *user_data )
{
  libspectrum_dword frame = frame_tstates();
  struct frame_end end;

  if( frame_keep_running( last_tstates, &end ) ) {
    elastic.stretching = 1;
    event_add( last_tstates + ELASTIC_CHECK_TSTATES, spectrum_frame_event );
    return;
  }

  if( use_elastic() || end.how == 'G' )
    elastic_log( end.how, last_tstates > frame ? last_tstates - frame : 0 );

  safety_net( z80.halted || end.waiting, end.hit_limit );

  /* Count this interrupt, unless the game is waiting for it (HALTed, or in
     a polling loop when it doesn't wait round its main loop): then its next
     update starts now. If it has just started its next update (reading the
     keys), this is that update's first */
  if( end.how == 'K' ) elastic.busy_frames = 0;
  if( z80.halted || ( end.how == 'W' && !end.loop_mode ) )
    elastic.busy_frames = 0;
  else
    elastic.busy_frames++;

  if( z80.halted ) {
    elastic.have_halt = 1;
    elastic.last_halt_frame = frames_since_reset;
  }

  if( spectrum_loop_detect_active )
    loop_frame_ended( z80.halted, last_tstates );
  if( joystick_auto_active ) joystick_auto_frame();

  elastic.stretching = elastic.stretch_scans = 0;
  elastic.frame_beep = 0;
  elastic.frame_length = last_tstates != frame ? last_tstates : 0;

  if( rzx_playback ) event_force_events();
  rzx_frame();
  psg_frame();
  spectrum_frame();
  z80_interrupt();
  rzx_frame_interrupt_complete();
  ui_joystick_poll();
  timer_estimate_speed();
  debugger_add_time_events();
  ui_event();
  ui_error_frame();
}

libspectrum_dword
spectrum_get_frame_count( void )
{
  return frames_since_reset;
}

static int
spectrum_init( void *context )
{
  spectrum_frame_event = event_register( spectrum_frame_event_fn,
					 "End of frame" );
  game_speed_reset();
  loop_detect_init();

  module_register( &module_info );

  debugger_system_variable_register( debugger_type_string,
      frame_count_name, spectrum_get_frame_count, NULL );

  return 0;
}

void
spectrum_register_startup( void )
{
  startup_manager_module dependencies[] = {
    STARTUP_MANAGER_MODULE_DEBUGGER,
    STARTUP_MANAGER_MODULE_EVENT,
    STARTUP_MANAGER_MODULE_SETUID,
  };
  startup_manager_register( STARTUP_MANAGER_MODULE_SPECTRUM, dependencies,
                            ARRAY_SIZE( dependencies ), spectrum_init, NULL, 
                            NULL );
}

int
spectrum_frame( void )
{
  libspectrum_dword frame_length;

  /* Reduce the t-state count of both the processor and all the events
     scheduled to occur. Done slightly differently if RZX playback is
     occurring */
  frame_length = rzx_playback ? tstates
			      : machine_current->timings.tstates_per_frame;

  /* A frame stretched or shortened by game speed isn't the normal length */
  if( !rzx_playback && elastic.frame_length )
    frame_length = elastic.frame_length;
  elastic.frame_length = 0;

  /* Game speed: keep a running count of emulated time, and plan the length
     of the next frame (this must happen before sound_frame(), which sets up
     the next frame's audio) */
  time_base += frame_length;
  spectrum_loop_detect_active =
    loop_trace != NULL || target_rate() > 0;
  {
    libspectrum_dword limit =
      machine_current->timings.tstates_per_frame *
      ( 1 + ELASTIC_MAX_EXTRA_FRAMES );
    if( limit > ULA_CONTENTION_SIZE - machine_current->timings.tstates_per_frame )
      limit = ULA_CONTENTION_SIZE - machine_current->timings.tstates_per_frame;
    gov.frame_len = governor_next_frame_length( limit );
  }

  tape_record_frame( frame_length );
  event_frame( frame_length );
  debugger_breakpoint_reduce_tstates( frame_length );
  tstates -= frame_length;
  if( z80.interrupts_enabled_at >= 0 )
    z80.interrupts_enabled_at -= frame_length;

  if( sound_enabled ) sound_frame();

  if( display_frame() ) return 1;
  printer_frame();

  /* Add an interrupt unless they're being generated by .rzx playback. A
     frame shortened by the governor ends early */
  if( !rzx_playback )
    event_add( gov.frame_len &&
               gov.frame_len < machine_current->timings.tstates_per_frame ?
               gov.frame_len : machine_current->timings.tstates_per_frame,
               spectrum_frame_event );

  loader_frame( frame_length );
  phantom_typist_frame();

  frames_since_reset++;

  return 0;
}

libspectrum_byte
spectrum_contend_delay_none( libspectrum_dword time )
{
  return 0;
}

static libspectrum_byte
contend_delay_common( libspectrum_dword time, int* timings, int offset )
{
  int line, tstates_through_line;

  line = 
    (libspectrum_signed_dword)( time - machine_current->line_times[ 0 ] ) /
    machine_current->timings.tstates_per_line;

  /* Work out where we are in this line, remembering that line_times[0] holds
     the first pixel we display, not the start of where the Spectrum produced
     the left border */
  tstates_through_line = time - machine_current->line_times[ 0 ] +
    ( machine_current->timings.left_border - DISPLAY_BORDER_WIDTH_COLS * 4 );

  tstates_through_line %= machine_current->timings.tstates_per_line;

  /* No contention in the upper and lower borders */
  if( line < DISPLAY_BORDER_HEIGHT                   ||
      line >= DISPLAY_BORDER_HEIGHT + DISPLAY_HEIGHT    ) return 0;

  /* Or in the left border */
  if( tstates_through_line < machine_current->timings.left_border - offset ) 
    return 0;

  /* Or the right border or retrace */
  if( tstates_through_line >= machine_current->timings.left_border +
                              machine_current->timings.horizontal_screen -
                              offset )
    return 0;

  /* We now know the ULA is reading the screen, so put in the appropriate
     delay */
  return timings[ tstates_through_line % 8 ];
}

libspectrum_byte
spectrum_contend_delay_65432100( libspectrum_dword time )
{
  return contend_delay_common( time, contention_pattern_65432100, 1 );
}

libspectrum_byte
spectrum_contend_delay_76543210( libspectrum_dword time )
{
  return contend_delay_common( time, contention_pattern_76543210, 4 );
}

/* What happens if we read from an unattached port? */
libspectrum_byte
spectrum_unattached_port(libspectrum_word port)
{
  int line, tstates_through_line, column;

  /* Return 0xff (idle bus) if we're in the top border */
  if( tstates < machine_current->line_times[ DISPLAY_BORDER_HEIGHT ] )
    return 0xff;

  /* Work out which line we're on, relative to the top of the screen */
  line = ( (libspectrum_signed_dword)tstates -
	   machine_current->line_times[ DISPLAY_BORDER_HEIGHT ] ) /
    machine_current->timings.tstates_per_line;

  /* Idle bus if we're in the lower border */
  if( line >= DISPLAY_HEIGHT ) return 0xff;

  /* Work out where we are in this line, remembering that line_times[] holds
     the first pixel we display, not the start of where the Spectrum produced
     the left border */
  tstates_through_line = tstates -
    machine_current->line_times[ DISPLAY_BORDER_HEIGHT + line ] +
    ( machine_current->timings.left_border - DISPLAY_BORDER_WIDTH_COLS * 4 );

  /* Idle bus if we're in the left border */
  if( tstates_through_line < machine_current->timings.left_border )
    return 0xff;

  /* Or the right border or retrace */
  if( tstates_through_line >= machine_current->timings.left_border +
                              machine_current->timings.horizontal_screen  )
    return 0xff;

  column = ( ( tstates_through_line -
	       machine_current->timings.left_border ) / 8 ) * 2;

  switch( tstates_through_line % 8) {

    /* The pattern of bytes returned here is the same as documented by
       Ramsoft in their 'Floating bus technical guide' at
       http://web.archive.org/web/20080509193736/http://www.ramsoft.bbk.org/floatingbus.html

       However, the timings used are based on the first byte being
       returned at 14338 (48K) and 14364 (128K) respectively, not
       14347 and 14368 as used by Ramsoft.

       In contrast to previous versions of this code, Arkanoid and
       Sidewize now work. */

    /* Attribute bytes */
    case 5: column++;
    /* fall through */
    case 3:
      return RAM[ memory_current_screen ][ display_attr_start[line] + column ];

    /* Screen data */
    case 4: column++;
    /* fall through */
    case 2:
      return RAM[ memory_current_screen ][ display_line_start[line] + column ];

    /* Idle bus */
    case 0: case 1: case 6: case 7:
      return 0xff;

  }

  return 0;		/* Keep gcc happy */
}

libspectrum_byte
spectrum_unattached_port_none( libspectrum_word port )
{
  /* Make compiler happy */
  (void) port;
  return 0xff;
}


/**
 *  References:
 *   http://sky.relative-path.com/zx/floating_bus.html
 *   https://sourceforge.net/p/fuse-emulator/bugs/360/
 *   https://www.usebox.net/jjm/blog/zx-spectrum-floating-bus/
 *   https://softspectrum48.weebly.com/notes/category/floating-bus
 *   https://sinclair.wiki.zxnet.co.uk/wiki/Floating_bus
 * 
 *  Not implemented and not really necessary to run the games:
 *   - Check if 128k paging is enabled
 *   - Return value = 0xff or last value that was written to, or read from, contended memory duringle idle intervals
 * 
 *  Tested with all known games:
 * 
 *   - A Yankee in Irak 1.3.3
 *   - Mr. Kung Fu 1.3 +2a/+3 version 
 *   - MONJAS 1.6 - Spanish
 *   - MONJAS 1.6 - English
 *   - Hell Yeah! v210131
 *   - Sidewize  +2A:+3 fix by Ast. A. Moore
 */
libspectrum_byte
spectrum_unattached_port_amstrad( libspectrum_word port )
{

  int game = 1;
  int line, tstates_through_line, column;

   /* Check port pattern 1 + (4 * n) */
  if (port <= 1 || port > 0x1000 || ((port - 1) & 3) != 0)
  {
    last_floating_bus_amstrad_value = 0xff;
    return 0xff;
  }

  /* Return 0xff (idle bus) if we're in the top border */
  if( tstates < machine_current->line_times[ DISPLAY_BORDER_HEIGHT ] )
  {
    last_floating_bus_amstrad_value = 0xff;
    return last_floating_bus_amstrad_value;
  }
    
  /* Work out which line we're on, relative to the top of the screen */
  line = ( (libspectrum_signed_dword)tstates -
	   machine_current->line_times[ DISPLAY_BORDER_HEIGHT ] ) /
    machine_current->timings.tstates_per_line;

  /* Idle bus if we're in the lower border */
  if( line >= DISPLAY_HEIGHT )
  {
    last_floating_bus_amstrad_value = 0xff;
    return (game) ? 0xff : last_floating_bus_amstrad_value;
  }
  /* Work out where we are in this line, remembering that line_times[] holds
     the first pixel we display, not the start of where the Spectrum produced
     the left border */
  tstates_through_line = tstates -
    machine_current->line_times[ DISPLAY_BORDER_HEIGHT + line ] +
    ( machine_current->timings.left_border - DISPLAY_BORDER_WIDTH_COLS * 4 );

  /* Idle bus if we're in the left border */
  if( tstates_through_line < machine_current->timings.left_border )
    return (game) ? 0xff : last_floating_bus_amstrad_value;

  /* Or the right border or retrace */
  if( tstates_through_line >= machine_current->timings.left_border +
                              machine_current->timings.horizontal_screen  )
    return (game) ? 0xff : last_floating_bus_amstrad_value;



  column = ( ( tstates_through_line -
	       machine_current->timings.left_border ) / 8 ) * 2;

  switch( (tstates_through_line - game) % 8 ) {

    /* The pattern of bytes returned here is the same as documented by
       Ramsoft in their 'Floating bus technical guide' at
       http://web.archive.org/web/20080509193736/http://www.ramsoft.bbk.org/floatingbus.html

       However, the timings used are based on the first byte being
       returned at 14338 (48K) and 14364 (128K) respectively, not
       14347 and 14368 as used by Ramsoft.

       In contrast to previous versions of this code, Arkanoid and
       Sidewize now work. */

    /* Attribute bytes */
    case 5: column++;
    case 3:
      last_floating_bus_amstrad_value = RAM[ memory_current_screen ][ display_attr_start[line] + column ] | 0x01;
      return last_floating_bus_amstrad_value;

    /* Screen data */
    case 4: column++;
    case 2:
      last_floating_bus_amstrad_value = RAM[ memory_current_screen ][ display_line_start[line] + column ] | 0x01;
      return last_floating_bus_amstrad_value;

    /* Idle bus */
    case 0: case 1: case 6: case 7:
      return (game) ? 0xff : last_floating_bus_amstrad_value;

  }

  return (game) ? 0xff : last_floating_bus_amstrad_value;

}

