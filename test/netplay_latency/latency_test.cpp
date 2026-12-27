/* Exercise the actual Libretro entry points and serial byte wait with a fake
 * frontend, without a commercial game ROM or network connection. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <libretro.h>
#include "hb_netpacket_wait.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <vector>

namespace {
const char *systemDir;
const char *latency;
retro_netpacket_callback callbacks;
unsigned registrations, polls, replies;
unsigned char pending[17];
bool hasPending, checkedEnglish, checkedFrench;

const retro_core_option_v2_definition *findOption(const retro_core_options_v2 *options)
{
   if (!options) return NULL;
   for (const retro_core_option_v2_definition *d = options->definitions; d->key; ++d)
      if (!strcmp(d->key, "gambatte_netlink_latency")) return d;
   return NULL;
}
void checkOptions(const retro_core_options_v2 *us, const retro_core_options_v2 *local)
{
   const retro_core_option_v2_definition *english = findOption(us);
   assert(english && !strcmp(english->desc, "Netplay Latency"));
   assert(!strcmp(english->default_value, "optimized"));
   assert(!strcmp(english->values[0].value, "standard"));
   assert(!strcmp(english->values[1].value, "optimized"));
   checkedEnglish = true;
   if (local) {
      const retro_core_option_v2_definition *french = findOption(local);
      assert(french && !strcmp(french->desc, "Latence réseau"));
      assert(!strcmp(french->values[0].value, english->values[0].value));
      assert(!strcmp(french->values[1].value, english->values[1].value));
      checkedFrench = true;
   }
}
bool RETRO_CALLCONV env(unsigned cmd, void *data)
{
   switch (cmd) {
      case RETRO_ENVIRONMENT_GET_CAN_DUPE:
         *static_cast<bool *>(data) = true; return true;
      case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
         *static_cast<const char **>(data) = systemDir; return true;
      case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
      case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
      case RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS:
      case RETRO_ENVIRONMENT_SET_MEMORY_MAPS:
         return true;
      case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION:
         *static_cast<unsigned *>(data) = 2; return true;
      case RETRO_ENVIRONMENT_GET_LANGUAGE:
         *static_cast<unsigned *>(data) = RETRO_LANGUAGE_FRENCH; return true;
      case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2: {
         checkOptions(static_cast<retro_core_options_v2 *>(data), NULL);
         return true;
      }
      case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2_INTL: {
         retro_core_options_v2_intl *options = static_cast<retro_core_options_v2_intl *>(data);
         checkOptions(options->us, options->local);
         return true;
      }
      case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
         *static_cast<bool *>(data) = false; return true;
      case RETRO_ENVIRONMENT_GET_VARIABLE: {
         retro_variable *var = static_cast<retro_variable *>(data);
         if (!strcmp(var->key, "gambatte_netlink_latency")) var->value = latency;
         else if (!strcmp(var->key, "gambatte_netlink_timing")) var->value = "v3j";
         else if (!strcmp(var->key, "gambatte_gb_link_mode")) var->value = "Not Connected";
         else if (!strcmp(var->key, "gambatte_gb_bootloader")) var->value = "disabled";
         else { var->value = NULL; return false; }
         return var->value != NULL;
      }
      case RETRO_ENVIRONMENT_SET_NETPACKET_INTERFACE:
         callbacks = *static_cast<retro_netpacket_callback *>(data);
         ++registrations;
         return true;
      default: return false;
   }
}
void RETRO_CALLCONV video(const void *, unsigned, unsigned, size_t) {}
size_t RETRO_CALLCONV audio(const int16_t *, size_t frames) { return frames; }
void RETRO_CALLCONV inputPoll() {}
int16_t RETRO_CALLCONV inputState(unsigned, unsigned, unsigned, unsigned) { return 0; }

void RETRO_CALLCONV sendFn(int flags, const void *buf, size_t n, uint16_t dst)
{
   assert(flags == (RETRO_NETPACKET_RELIABLE | RETRO_NETPACKET_FLUSH_HINT));
   const unsigned char *p = static_cast<const unsigned char *>(buf);
   assert(n == sizeof(pending) && p[0] == 'Q' && dst == 51 && !hasPending);
   memcpy(pending, buf, n);
   pending[0] = 'R'; pending[3] = 0xA5;
   hasPending = true;
   polls = 0;
}
void RETRO_CALLCONV poll()
{
   // Delay the reply for at least one actual sleep in the serial path.
   if (hasPending && ++polls >= 3) {
      callbacks.receive(pending, sizeof(pending), 51);
      hasPending = false;
      ++replies;
   }
}
void runRoom(const char *mode)
{
   latency = mode;
   hasPending = false; replies = 0;
   callbacks.start(0, sendFn, poll);
   assert(callbacks.connected(51));
   assert(!callbacks.connected(72));
   // Change the option DURING the session; it must apply only next time.
   latency = mode && !strcmp(mode, "standard") ? "optimized" : "standard";
   const unsigned char *ram = static_cast<const unsigned char *>(retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM));
   assert(ram);
   for (unsigned i = 0; i < 60; ++i) {
      retro_run();
      if (ram[1] == 0xC5) break;
   }
   assert(ram[0] == 0xA5 && ram[1] == 0xC5 && replies == 1);
   callbacks.stop();
   retro_reset();
}
void testWaits()
{
#if defined(__linux__) && defined(PR_GET_TIMERSLACK) && defined(PR_SET_TIMERSLACK)
   const int original = prctl(PR_GET_TIMERSLACK, 0UL, 0UL, 0UL, 0UL);
   const bool changed = original > 0 && prctl(PR_SET_TIMERSLACK, 500000UL, 0UL, 0UL, 0UL) == 0;
#endif
   assert(!strcmp(hb_netpacket_wait::sleep_us(100, false), "nanosleep-standard"));
#if defined(__linux__) && defined(PR_GET_TIMERSLACK) && defined(PR_SET_TIMERSLACK)
   if (changed) assert(prctl(PR_GET_TIMERSLACK, 0UL, 0UL, 0UL, 0UL) == 500000);
#endif
   const char *backend = hb_netpacket_wait::sleep_us(100, true);
   assert(strcmp(backend, "nanosleep-standard") && strcmp(backend, "no-wait"));
#if defined(__linux__) && defined(PR_GET_TIMERSLACK) && defined(PR_SET_TIMERSLACK)
   if (changed) {
      assert(prctl(PR_GET_TIMERSLACK, 0UL, 0UL, 0UL, 0UL) == 500000);
      assert(prctl(PR_SET_TIMERSLACK, static_cast<unsigned long>(original), 0UL, 0UL, 0UL) == 0);
   }
#endif
   printf("PASS: standard/optimized wait paths and timer-slack restoration (%s)\n", backend);
}
}

int main(int argc, char **argv)
{
   assert(argc == 2);
   systemDir = argv[1];
   testWaits();
   retro_set_environment(env);
   retro_set_video_refresh(video);
   retro_set_audio_sample_batch(audio);
   retro_set_input_poll(inputPoll);
   retro_set_input_state(inputState);
   retro_init();
   assert(registrations == 0 && checkedEnglish);
#ifndef HAVE_NO_LANGEXTRA
   assert(checkedFrench);
#endif
   std::vector<unsigned char> rom(0x8000, 0);
   rom[0x101] = 0xC3; rom[0x102] = 0x50; rom[0x103] = 1;
   memcpy(&rom[0x134], "NETWAITTEST", 11);
   unsigned char checksum = 0;
   for (unsigned i = 0x134; i <= 0x14C; ++i) checksum = checksum - rom[i] - 1;
   rom[0x14D] = checksum;
   const unsigned char program[] = {
      0xF3, 0x31, 0xFF, 0xDF,           // DI; LD SP,$DFFF
      0xAF, 0xEA, 1, 0xC0,             // clear done flag
      0x3E, 0x42, 0xE0, 1,             // SB=$42
      0x3E, 0x81, 0xE0, 2,             // SC=internal clock/start
      0xF0, 2, 0xE6, 0x80, 0x20, 0xFA, // wait for SC start cleared
      0xF0, 1, 0xEA, 0, 0xC0,          // save received SB
      0x3E, 0xC5, 0xEA, 1, 0xC0,        // set done flag
      0x18, 0xFE                        // loop
   };
   memcpy(&rom[0x150], program, sizeof(program));
   retro_game_info info = {"netwait-test.gb", &rom[0], rom.size(), NULL};
   assert(retro_load_game(&info));
   assert(registrations == 1 && !strcmp(callbacks.protocol_version, "gambatte-hb-link-6"));
   runRoom("standard");
   runRoom("optimized");
   runRoom(NULL); // missing variable defaults to optimized
   retro_unload_game();
   retro_deinit();
   puts("PASS: real Libretro serial transfer in each mode, room-latched setting, EN/FR options, unchanged protocol");
   return 0;
}
