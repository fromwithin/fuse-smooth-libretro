// Compatibility sound functions

#include <stdlib.h>

#include <libspectrum.h>
#include <externs.h>
#include <sound.h>

/* libretro always takes interleaved stereo. Fuse produces stereo only when
   AY stereo separation is on, and mono otherwise; Fuse 1.6.0's sound.c was
   patched to duplicate the mono samples itself, while 1.10.1's sound
   pipeline (output mixer, speaker filters) is left to work in the channel
   count it chose, and the duplication happens here instead. */
static int lowlevel_stereo = 1;
static libspectrum_signed_word *stereo_buffer = NULL;
static size_t stereo_buffer_frames = 0;

int sound_lowlevel_init(const char *device, int *freqptr, int *stereoptr)
{
   (void)device;
   *freqptr = 44100;
   lowlevel_stereo = *stereoptr != SOUND_STEREO_AY_NONE;
   return 0;
}

void sound_lowlevel_end(void)
{
   free(stereo_buffer);
   stereo_buffer = NULL;
   stereo_buffer_frames = 0;
}

void sound_lowlevel_frame(libspectrum_signed_word *data, int len)
{
   if (lowlevel_stereo)
   {
      audio_cb( data, (size_t)len / 2 );
   }
   else if (len > 0)
   {
      size_t frames = (size_t)len, i;

      if (stereo_buffer_frames < frames)
      {
         libspectrum_signed_word *grown =
            realloc(stereo_buffer, frames * 2 * sizeof(*grown));

         if (!grown)
         {
            some_audio = 1;
            return;
         }

         stereo_buffer = grown;
         stereo_buffer_frames = frames;
      }

      for (i = 0; i < frames; i++)
         stereo_buffer[i * 2] = stereo_buffer[i * 2 + 1] = data[i];

      audio_cb( stereo_buffer, frames );
   }

   some_audio = 1;
}
