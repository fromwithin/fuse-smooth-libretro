/* Minimal libretro frontend for testing the core headlessly.

   usage: testfe CORE.so CONTENT [FRAMES] [key=value ...] [options]

   key=value      set a core option (others take the core's defaults)
   -report N      print a line of statistics every N frames
   -serialtest N  after the run, save state, run N frames, load the state
                  and check the N frames repeat exactly; then check again
                  while saving and loading state every frame (as run-ahead
                  does)
   -reload N      then unload, deinit, init and load the content N times
   -optat N k=v   change core option k to v at frame N (up to 16)
   -loadat N      save and load state at frame N (up to 16)
   -strip         with -serialtest, blank the last 8 bytes of each state
                  saved in the run-ahead check
   -loadstate F   load the state in file F before the first frame
   -savestate F   save state to file F after the run (before -serialtest);
                  with -loadstate, these check that one core's states load
                  in another
   -quiet         hide the core's log messages below warnings

   Environment: TESTFE_RA=N sets controller device N on both ports;
   TESTFE_SYSTEM is the system directory (default /tmp/testfe-system);
   NO_DLCLOSE=1 keeps the core loaded at exit (for leak checkers).

   The statistics are audio frames per retro_run, video frames, and the
   16-bit counter at Spectrum address 0x9000 (read through the core's memory
   map), which the test programs in testdata/ increment once per main-loop
   pass.

   Build: gcc -O2 -I../src testfe.c -o testfe -ldl -lm */

#include <dlfcn.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "libretro.h"

static struct { char key[64]; char value[64]; } vars[256];
static int nvars;
static int vars_updated;
static int opt_frame[16], nopts, load_frame[16], nloads;
static char *opt_kv[16];
static const char *loadstate, *savestate;

static void set_var(const char *k, const char *v)
{
   int i;
   for (i = 0; i < nvars; i++)
      if (!strcmp(vars[i].key, k)) { snprintf(vars[i].value, 64, "%s", v); return; }
   snprintf(vars[nvars].key, 64, "%s", k);
   snprintf(vars[nvars++].value, 64, "%s", v);
}

static const char *get_var(const char *k)
{
   int i;
   for (i = 0; i < nvars; i++)
      if (!strcmp(vars[i].key, k)) return vars[i].value;
   return NULL;
}

static int quiet_log = 0;
static void log_fn(enum retro_log_level level, const char *fmt, ...)
{
   va_list ap;
   if (quiet_log && level < RETRO_LOG_WARN) return;
   va_start(ap, fmt);
   fprintf(stderr, "[core %d] ", level);
   vfprintf(stderr, fmt, ap);
   va_end(ap);
}

static struct retro_memory_descriptor mem_descs[64];
static unsigned n_mem_descs;

static bool env(unsigned cmd, void *data)
{
   switch (cmd)
   {
   case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
      ((struct retro_log_callback *)data)->log = log_fn;
      return true;
   case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
      *(const char **)data = getenv("TESTFE_SYSTEM") ? getenv("TESTFE_SYSTEM")
                                                     : "/tmp/testfe-system";
      return true;
   case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
      return true;
   case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION:
      *(unsigned *)data = 2;
      return true;
   case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2:
   {
      const struct retro_core_options_v2 *o = data;
      const struct retro_core_option_v2_definition *d;
      for (d = o->definitions; d->key; d++)
         if (!get_var(d->key))
            set_var(d->key, d->default_value ? d->default_value : d->values[0].value);
      return true;
   }
   case RETRO_ENVIRONMENT_GET_VARIABLE:
   {
      struct retro_variable *v = data;
      v->value = get_var(v->key);
      return v->value != NULL;
   }
   case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
      *(bool *)data = vars_updated;
      vars_updated = 0;
      return true;
   case RETRO_ENVIRONMENT_GET_MESSAGE_INTERFACE_VERSION:
      *(unsigned *)data = 1;
      return true;
   case RETRO_ENVIRONMENT_SET_MESSAGE_EXT:
      fprintf(stderr, "[msg] %s\n", ((struct retro_message_ext *)data)->msg);
      return true;
   case RETRO_ENVIRONMENT_SET_MESSAGE:
      fprintf(stderr, "[msg] %s\n", ((struct retro_message *)data)->msg);
      return true;
   case RETRO_ENVIRONMENT_SET_MEMORY_MAPS:
   {
      const struct retro_memory_map *m = data;
      n_mem_descs = m->num_descriptors < 64 ? m->num_descriptors : 64;
      memcpy(mem_descs, m->descriptors, n_mem_descs * sizeof(*mem_descs));
      return true;
   }
   case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME:
   case RETRO_ENVIRONMENT_SET_CONTROLLER_INFO:
   case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
   case RETRO_ENVIRONMENT_SET_DISK_CONTROL_INTERFACE:
   case RETRO_ENVIRONMENT_SET_DISK_CONTROL_EXT_INTERFACE:
   case RETRO_ENVIRONMENT_SET_GEOMETRY:
   case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
   case RETRO_ENVIRONMENT_SET_VARIABLES:
      return true;
   }
   return false;
}

static unsigned long frame_audio, total_audio, video_frames;
static uint32_t video_hash;
static unsigned last_w, last_h;
static double audio_sumsq, audio_l, audio_r, audio_diff;

static void video_cb(const void *data, unsigned w, unsigned h, size_t pitch)
{
   unsigned y, x;
   uint32_t hsh = 2166136261u;
   video_frames++;
   last_w = w; last_h = h;
   if (!data) return;
   for (y = 0; y < h; y++)
   {
      const uint16_t *row = (const uint16_t *)((const uint8_t *)data + y * pitch);
      for (x = 0; x < w; x++) { hsh ^= row[x]; hsh *= 16777619u; }
   }
   video_hash = hsh;
}

static size_t audio_batch(const int16_t *data, size_t frames)
{
   size_t i;
   frame_audio += frames;
   total_audio += frames;
   for (i = 0; i < frames * 2; i++) audio_sumsq += (double)data[i] * data[i];
   for (i = 0; i < frames; i++)
   {
      audio_l += (double)data[2*i] * data[2*i];
      audio_r += (double)data[2*i+1] * data[2*i+1];
      audio_diff += (double)(data[2*i] - data[2*i+1]) * (data[2*i] - data[2*i+1]);
   }
   return frames;
}
static void audio_sample(int16_t l, int16_t r) { (void)l; (void)r; }
static void input_poll(void) {}
static int16_t input_state(unsigned port, unsigned device, unsigned index, unsigned id)
{ (void)port; (void)device; (void)index; (void)id; return 0; }

static int read_mem16(unsigned addr)
{
   unsigned i;
   for (i = 0; i < n_mem_descs; i++)
      if (addr >= mem_descs[i].start && addr + 1 < mem_descs[i].start + mem_descs[i].len && mem_descs[i].ptr)
      {
         const uint8_t *p = (const uint8_t *)mem_descs[i].ptr + (addr - mem_descs[i].start);
         return p[0] | (p[1] << 8);
      }
   return -1;
}

#define SYM(name) do { *(void **)&name = dlsym(h, #name); if (!name) { fprintf(stderr, "missing %s\n", #name); return 1; } } while (0)

int main(int argc, char **argv)
{
   void *h;
   void (*retro_set_environment)(retro_environment_t);
   void (*retro_set_video_refresh)(retro_video_refresh_t);
   void (*retro_set_audio_sample)(retro_audio_sample_t);
   void (*retro_set_audio_sample_batch)(retro_audio_sample_batch_t);
   void (*retro_set_input_poll)(retro_input_poll_t);
   void (*retro_set_input_state)(retro_input_state_t);
   void (*retro_init)(void);
   void (*retro_deinit)(void);
   bool (*retro_load_game)(const struct retro_game_info *);
   void (*retro_get_system_av_info)(struct retro_system_av_info *);
   void (*retro_set_controller_port_device)(unsigned, unsigned);
   void (*retro_unload_game)(void);
   void (*retro_run)(void);
   size_t (*retro_serialize_size)(void);
   bool (*retro_serialize)(void *, size_t);
   bool (*retro_unserialize)(const void *, size_t);
   struct retro_game_info info;
   FILE *f;
   long len;
   void *buf;
   int frames = 300, i, serialtest = 0, report = 50, reloads = 0, strip = 0;
   unsigned long min_a = ~0UL, max_a = 0;

   if (argc < 3) { fprintf(stderr, "usage\n"); return 1; }
   h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
   if (!h) { fprintf(stderr, "%s\n", dlerror()); return 1; }
   SYM(retro_set_environment); SYM(retro_set_video_refresh); SYM(retro_set_audio_sample);
   SYM(retro_set_audio_sample_batch); SYM(retro_set_input_poll); SYM(retro_set_input_state);
   SYM(retro_get_system_av_info); SYM(retro_set_controller_port_device);
   SYM(retro_init); SYM(retro_deinit); SYM(retro_load_game); SYM(retro_unload_game);
   SYM(retro_run); SYM(retro_serialize_size); SYM(retro_serialize); SYM(retro_unserialize);

   for (i = 3; i < argc; i++)
   {
      char *eq = strchr(argv[i], '=');
      if (!strcmp(argv[i], "-serialtest") && i + 1 < argc) serialtest = atoi(argv[++i]);
      else if (!strcmp(argv[i], "-report") && i + 1 < argc) report = atoi(argv[++i]);
      else if (!strcmp(argv[i], "-reload") && i + 1 < argc) reloads = atoi(argv[++i]);
      else if (!strcmp(argv[i], "-quiet")) quiet_log = 1;
      else if (!strcmp(argv[i], "-optat") && i + 2 < argc && nopts < 16)
      { opt_frame[nopts] = atoi(argv[++i]); opt_kv[nopts++] = argv[++i]; }
      else if (!strcmp(argv[i], "-loadat") && i + 1 < argc && nloads < 16)
         load_frame[nloads++] = atoi(argv[++i]);
      else if (!strcmp(argv[i], "-strip")) strip = 1;
      else if (!strcmp(argv[i], "-loadstate") && i + 1 < argc) loadstate = argv[++i];
      else if (!strcmp(argv[i], "-savestate") && i + 1 < argc) savestate = argv[++i];
      else if (eq) { *eq = 0; set_var(argv[i], eq + 1); }
      else frames = atoi(argv[i]);
   }

   f = fopen(argv[2], "rb");
   if (!f) { perror(argv[2]); return 1; }
   fseek(f, 0, SEEK_END); len = ftell(f); fseek(f, 0, SEEK_SET);
   buf = malloc(len); if (fread(buf, 1, len, f) != (size_t)len) return 1; fclose(f);

   retro_set_environment(env);
   retro_set_video_refresh(video_cb);
   retro_set_audio_sample(audio_sample);
   retro_set_audio_sample_batch(audio_batch);
   retro_set_input_poll(input_poll);
   retro_set_input_state(input_state);
   retro_init();

   memset(&info, 0, sizeof(info));
   info.path = argv[2]; info.data = buf; info.size = len;
   if (!retro_load_game(&info)) { fprintf(stderr, "load failed\n"); return 1; }
   if (getenv("TESTFE_RA"))
   {
      /* What RetroArch does after a successful load */
      struct retro_system_av_info av;
      retro_get_system_av_info(&av);
      retro_set_controller_port_device(0, atoi(getenv("TESTFE_RA")));
      retro_set_controller_port_device(1, atoi(getenv("TESTFE_RA")));
      vars_updated = 1;
   }

   if (loadstate)
   {
      size_t sz = retro_serialize_size(), got;
      unsigned char *st = malloc(sz + 1);
      FILE *sf = fopen(loadstate, "rb");
      if (!sf) { perror(loadstate); return 1; }
      got = fread(st, 1, sz + 1, sf);
      fclose(sf);
      if (got != sz || !retro_unserialize(st, sz))
      { printf("LOADSTATE failed (%zu bytes, core wants %zu)\n", got, sz); return 1; }
      free(st);
   }

   {
      int start_count = -1, prev_count = -1;
      for (i = 0; i < frames; i++)
      {
         int k;
         for (k = 0; k < nopts; k++)
            if (opt_frame[k] == i)
            {
               char kv[128], *eq;
               snprintf(kv, sizeof(kv), "%s", opt_kv[k]);
               if ((eq = strchr(kv, '='))) { *eq = 0; set_var(kv, eq + 1); vars_updated = 1; }
            }
         for (k = 0; k < nloads; k++)
            if (load_frame[k] == i)
            {
               size_t sz = retro_serialize_size();
               unsigned char *st = malloc(sz);
               if (!retro_serialize(st, sz) || !retro_unserialize(st, sz))
                  printf("loadat %d failed\n", i);
               free(st);
            }
         frame_audio = 0;
         retro_run();
         if (i > 5) { if (frame_audio < min_a) min_a = frame_audio; if (frame_audio > max_a) max_a = frame_audio; }
         if (i == 100) start_count = read_mem16(0x9000);
         if (report && (i + 1) % report == 0)
         {
            int c = read_mem16(0x9000);
            printf("frame %d: audio this run %lu, video %lux%u hash %08x, counter %d (+%d)\n",
                   i + 1, frame_audio, (unsigned long)last_w, last_h, video_hash, c,
                   prev_count >= 0 ? c - prev_count : 0);
            prev_count = c;
         }
      }
      {
         int end_count = read_mem16(0x9000);
         printf("SUMMARY frames=%d audio_total=%lu audio_per_run[min=%lu max=%lu] video_frames=%lu rms=%.1f",
                frames, total_audio, min_a, max_a, video_frames,
                total_audio ? sqrt(audio_sumsq / (total_audio * 2)) : 0.0);
         if (start_count >= 0 && frames > 100)
            printf(" counter_rate=%.3f/frame", (double)(end_count - start_count) / (frames - 100));
         if (total_audio)
            printf(" rmsL=%.1f rmsR=%.1f rmsL-R=%.1f", sqrt(audio_l / total_audio), sqrt(audio_r / total_audio), sqrt(audio_diff / total_audio));
         printf("\n");
      }
   }

   if (savestate)
   {
      size_t sz = retro_serialize_size();
      unsigned char *st = malloc(sz);
      FILE *sf = fopen(savestate, "wb");
      if (!sf) { perror(savestate); return 1; }
      if (!retro_serialize(st, sz) || fwrite(st, 1, sz, sf) != sz)
      { printf("SAVESTATE failed\n"); return 1; }
      fclose(sf);
      free(st);
   }

   if (serialtest > 0)
   {
      size_t sz = retro_serialize_size();
      unsigned char *state = malloc(sz), *state2 = malloc(sz);
      uint32_t hashes[2][1024];
      int counters[2][1024];
      int pass, ok = 1;
      if (!retro_serialize(state, sz)) { printf("SERIAL serialize failed\n"); return 1; }
      for (pass = 0; pass < 2; pass++)
      {
         if (pass == 1 && !retro_unserialize(state, sz)) { printf("SERIAL unserialize failed\n"); return 1; }
         for (i = 0; i < serialtest && i < 1024; i++)
         {
            retro_run();
            hashes[pass][i] = video_hash;
            counters[pass][i] = read_mem16(0x9000);
         }
      }
      for (i = 0; i < serialtest && i < 1024; i++)
         if (hashes[0][i] != hashes[1][i] || counters[0][i] != counters[1][i])
         { printf("SERIAL mismatch at frame %d (counter %d vs %d)\n", i, counters[0][i], counters[1][i]); ok = 0; break; }
      /* Unserialize every frame, as run-ahead does, and check it still matches */
      if (!retro_unserialize(state, sz)) return 1;
      for (i = 0; i < serialtest && i < 1024; i++)
      {
         retro_run();
         retro_serialize(state2, sz);
         if (strip) memset(state2 + sz - 8, 0xFF, 8);
         retro_unserialize(state2, sz);
         if (hashes[0][i] != video_hash || counters[0][i] != read_mem16(0x9000))
         { printf("SERIAL runahead-style mismatch at frame %d (counter %d vs %d)\n", i, counters[0][i], read_mem16(0x9000)); ok = 0; break; }
      }
      printf("SERIAL size=%zu %s\n", sz, ok ? "deterministic" : "MISMATCH");
   }

   for (i = 0; i < reloads; i++)
   {
      retro_unload_game();
      retro_deinit();
      retro_init();
      if (!retro_load_game(&info)) { printf("RELOAD %d failed\n", i); return 1; }
      retro_run();
   }
   if (reloads) printf("RELOAD %d cycles ok\n", reloads);

   retro_unload_game();
   retro_deinit();
   if (!getenv("NO_DLCLOSE")) dlclose(h);
   return 0;
}
