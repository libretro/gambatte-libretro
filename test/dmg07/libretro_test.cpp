/* Exercise the real Libretro callbacks and emulated serial port, using
 * synthetic diagnostic ROMs and scripted remote transport endpoints.
 * Build with test/dmg07/clock_test.mk, no RetroArch binary or ROM required. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <libretro.h>
#include "dmg07_transport.h"
#include "dmg07_games.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <deque>
#include <vector>

using gambatte::Dmg07Hub;
using gambatte::Dmg07Transport;
using gambatte::Dmg07PacketSink;
typedef Dmg07Hub::Byte Byte;

namespace {
const uint16_t ids[4] = {0, 51, 72, 901};
struct Round { Byte out[4], in[4]; };
std::vector<Round> rounds;
Dmg07Hub reference;
unsigned endRound;
struct Packet {
   unsigned src, dst;
   std::vector<Byte> bytes;
};
std::deque<Packet> pending;
unsigned actualPort, simulatedPos[4], registrationCount, sentPackets, groupPackets;
bool nextOptionUpdate, sawAbortMessage, classicTest, startingClient;
unsigned classicReplies;
const char *systemDir = NULL;
const char *deviceOption = "DMG-07";
const char *latencyOption = NULL;
unsigned latencyReads;
retro_netpacket_callback callbacks;

struct Sink : Dmg07PacketSink {
   unsigned src;
   explicit Sink(unsigned port) : src(port) {}
   void send(uint16_t to, const Byte *p, size_t n) {
      unsigned dst = 0;
      while (dst < 4 && ids[dst] != to) ++dst;
      assert(dst < 4 && dst != src);
      Packet packet;
      packet.src = src; packet.dst = dst;
      packet.bytes.assign(p, p+n);
      pending.push_back(packet);
   }
};
Sink s0(0), s1(1), s2(2), s3(3);
Dmg07Transport host(s0), p1(s1), p2(s2), p3(s3);
Dmg07Transport *nodes[4] = {&host,&p1,&p2,&p3};

void RETRO_CALLCONV sendFn(int flags, const void *buf, size_t n, uint16_t dst) {
   assert(flags == (RETRO_NETPACKET_RELIABLE | RETRO_NETPACKET_FLUSH_HINT));
   assert(n >= 12);
   assert(!startingClient); // the frontend cannot route packets during start
   const Byte *p = static_cast<const Byte *>(buf);
   if (classicTest) {
      assert(n == 17 && p[0] == 'Q' && dst == ids[1]);
      Packet reply;
      reply.src = 1; reply.dst = 0;
      reply.bytes.assign(p,p+n);
      reply.bytes[0] = 'R';
      reply.bytes[3] = static_cast<Byte>(0xA0 + classicReplies++);
      pending.push_back(reply);
   } else {
      Sink actual(actualPort);
      actual.send(dst, p, n);
   }
   ++sentPackets;
   if (p[3] == Dmg07Transport::Group) ++groupPackets;
}
void RETRO_CALLCONV poll() {
   // Deliver FIFO in-memory packets, and clock the scripted remote peers.
   // No recursive call into the real core from the send callback.
   for (unsigned pass = 0; pass < 100; ++pass) {
      bool changed = false;
      while (!pending.empty()) {
         Packet m = pending.front(); pending.pop_front();
         if (m.dst == actualPort)
            callbacks.receive(&m.bytes[0], m.bytes.size(), ids[m.src]);
         else
            assert(nodes[m.dst]->receive(ids[m.src], &m.bytes[0], m.bytes.size()));
         changed = true;
      }
      for (unsigned port = 0; port < 4; ++port) {
         if (port == actualPort) continue;
         Dmg07Transport &t = *nodes[port];
         while (t.canExchange()) {
            unsigned index = simulatedPos[port]++;
            Byte in = 0;
            Byte out = index < rounds.size() ? rounds[index].out[port] : 0;
            assert(t.exchange(out, index < rounds.size(), in) == Dmg07Transport::Clocked);
            if (index < rounds.size()) assert(in == rounds[index].in[port]);
            changed = true;
            // Host alone can clock forever. It only needs the diagnostic
            // sequence, and waits once its admitted real client is due.
            if (port == 0 && index >= rounds.size() + 16) break;
         }
      }
      if (!changed) return;
   }
   assert(false && "fake frontend live loop");
}
bool RETRO_CALLCONV env(unsigned cmd, void *data) {
   switch (cmd) {
      case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
         *static_cast<const char **>(data) = systemDir;
         return systemDir != NULL;
      case RETRO_ENVIRONMENT_GET_CAN_DUPE:
         *static_cast<bool *>(data) = true; return true;
      case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
      case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
      case RETRO_ENVIRONMENT_SET_VARIABLES:
      case RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS:
      case RETRO_ENVIRONMENT_SET_MEMORY_MAPS:
         return true;
      case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION:
         *static_cast<unsigned *>(data) = 2; return true;
      case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2:
      case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2_INTL:
         return true;
      case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
         *static_cast<bool *>(data) = nextOptionUpdate;
         nextOptionUpdate = false;
         return true;
      case RETRO_ENVIRONMENT_GET_VARIABLE: {
         retro_variable *var = static_cast<retro_variable *>(data);
         if (!strcmp(var->key, "gambatte_netlink_device")) {
            var->value = deviceOption;
            return deviceOption != NULL;
         }
         else if (!strcmp(var->key, "gambatte_netlink_latency")) {
            ++latencyReads;
            var->value = latencyOption;
            return latencyOption != NULL;
         }
         else if (!strcmp(var->key, "gambatte_netlink_timing")) var->value = "v3j";
         else if (!strcmp(var->key, "gambatte_gb_link_mode")) var->value = "Not Connected";
         else if (!strcmp(var->key, "gambatte_gb_bootloader")) var->value = "disabled";
         else { var->value = NULL; return false; }
         return true;
      }
      case RETRO_ENVIRONMENT_SET_NETPACKET_INTERFACE:
         callbacks = *static_cast<retro_netpacket_callback *>(data);
         ++registrationCount;
         return true;
      case RETRO_ENVIRONMENT_SET_MESSAGE: {
         retro_message *msg = static_cast<retro_message *>(data);
         if (strstr(msg->msg, "DMG-07:") && strstr(msg->msg, "reconnect"))
            sawAbortMessage = true;
         return true;
      }
      default: return false;
   }
}
void RETRO_CALLCONV video(const void *, unsigned, unsigned, size_t) {}
size_t RETRO_CALLCONV audio(const int16_t *, size_t frames) { return frames; }
void RETRO_CALLCONV inputPoll() {}
int16_t RETRO_CALLCONV inputState(unsigned, unsigned, unsigned, unsigned) { return 0; }

void add(Byte master, Byte a, Byte b, Byte c) {
   Round r;
   r.out[0] = master; r.out[1] = a; r.out[2] = b; r.out[3] = c;
   reference.output(r.in);
   reference.advance(r.out, reference.ports());
   rounds.push_back(r);
}
void diagnosticScript(unsigned mask, unsigned rate, unsigned size, bool shifted = false, bool delayedReplies = false) {
   rounds.clear();
   reference.reset();
   reference.setPorts(1);
   if (delayedReplies) {
      // Real F-1 Race trace: first FE precedes the ACK pair, and SIZE
      // arrives on the next FE. Remote clients join at that boundary.
      add(0,0,0,0); add(0x88,0,0,0); add(0x88,0,0,0); add(rate,0,0,0);
      reference.setPorts(static_cast<Byte>(mask));
      add(size,0,0,0);
      add(0x88,0x88,0x88,0x88); add(0x88,0x88,0x88,0x88);
      add(rate,rate,rate,rate); add(size,size,size,size);
      assert(reference.readyPorts() == mask);
      assert(reference.rate() == rate && reference.packetSize() == size);
   } else {
      add(0x88,0,0,0); add(0x88,0,0,0); add(rate,0,0,0); add(size,0,0,0);
      reference.setPorts(static_cast<Byte>(mask));
      add(0x88,0x88,0x88,0x88); add(0x88,0x88,0x88,0x88);
      add(rate,0,0,0); add(size,0,0,0);
      if (shifted) add(0x88,0x88,0x88,0x88);
   }
   for (unsigned i = 0; i < 4 && reference.phase() == Dmg07Hub::Ping; ++i) add(0xAA,0,0,0);
   for (unsigned i = 0; i < 5; ++i) add(0,0,0,0);
   assert(reference.phase() == Dmg07Hub::Data);
   for (unsigned i = 0; i < 3*4*size; ++i)
      add(0x10+i, 0x40+i, 0x80+i, 0xA0+i);
   endRound = rounds.size();
}
struct Rom {
   std::vector<Byte> bytes;
   unsigned at;
   Rom() : bytes(0x8000, 0), at(0x150) {
      bytes[0x101] = 0xC3; bytes[0x102] = 0x50; bytes[0x103] = 1;
      setTitle("DMG07NETTEST");
   }
   void setTitle(const char *title, Byte pad = 0, bool cgbFlag = false) {
      size_t const len = strlen(title);
      assert(len <= (cgbFlag ? 15u : 16u));
      memset(&bytes[0x134], pad, 16);
      memcpy(&bytes[0x134], title, len);
      if (cgbFlag) bytes[0x143] = 0x80;
      updateHeaderChecksum();
   }
   void enableBatteryRam() {
      bytes[0x147] = 0x03; // MBC1 with RAM and battery
      bytes[0x149] = 0x02; // 8 KiB SRAM
      updateHeaderChecksum();
   }
   void updateHeaderChecksum() {
      Byte sum = 0;
      for (unsigned i = 0x134; i <= 0x14C; ++i)
         sum = static_cast<Byte>(sum - bytes[i] - 1);
      bytes[0x14D] = sum;
   }
   void emit(Byte a) { bytes[at++] = a; }
   void emit(Byte a, Byte b) { emit(a); emit(b); }
   void emit(Byte a, Byte b, Byte c) { emit(a); emit(b); emit(c); }
   void store(unsigned addr) { emit(0xEA, addr & 0xFF, addr >> 8); }
   void writeReg(Byte r, Byte val) { emit(0x3E,val,0xE0); emit(r); }
   void program(unsigned first, unsigned port, bool internal = false) {
      emit(0xF3); emit(0x31,0xFF,0xDF); // DI, stack
      emit(0xAF); store(0xC0F0); // done flag
      emit(0x3E,0x5A); store(0xC0F1); // boot marker
      emit(0x3E,8); store(0xFFFF); // enable serial interrupt in IE
      for (unsigned i = first; i < endRound; ++i) {
         writeReg(0x0F,0);
         writeReg(1, rounds[i].out[port]);
         writeReg(2, internal ? 0x81 : 0x80);
         emit(0x76); // HALT until serial interrupt
         emit(0xF0,2); emit(0xE6,0x80); emit(0x20,0xFA); // poll SC
         emit(0xF0,1); store(0xC100+i);
         emit(0xF0,0x0F); emit(0xE6,8); store(0xC200+i);
      }
      emit(0x3E,0xA5); store(0xC0F0);
      emit(0x18,0xFE);
   }
};
void load(Rom &rom) {
   retro_game_info info = { "dmg07-test.gb", &rom.bytes[0], rom.bytes.size(), NULL };
   unsigned const before = registrationCount;
   assert(retro_load_game(&info));
   assert(registrationCount == before + 1);
}
// Seed the whole battery-backed RAM with a deterministic pattern.
void checkBatteryRam(bool initialize) {
   size_t const size = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
   assert(size == 8192);
   Byte *const ram = static_cast<Byte *>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
   assert(ram);
   for (size_t i = 0; i < size; ++i) {
      Byte const value = static_cast<Byte>(i * 31 + 17);
      if (initialize) ram[i] = value;
      else assert(ram[i] == value);
   }
}
void waitDone(unsigned first, unsigned port) {
   const Byte *ram = static_cast<const Byte *>(retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM));
   assert(ram);
   for (unsigned frame = 0; frame < 100; ++frame) {
      retro_run();
      if (ram[0xF0] == 0xA5) break;
   }
   assert(ram[0xF0] == 0xA5);
   for (unsigned i = first; i < endRound; ++i) {
      if (ram[0x100+i] != rounds[i].in[port])
         fprintf(stderr, "Port %u byte %u got %02X expected %02X\n",
                 port, i, ram[0x100+i], rounds[i].in[port]);
      assert(ram[0x100+i] == rounds[i].in[port]);
      assert(ram[0x200+i] == 8);
   }
}
void resetBus(unsigned port) {
   actualPort = port;
   pending.clear();
   sentPackets = groupPackets = 0;
   sawAbortMessage = classicTest = false;
   classicReplies = 0;
   for (unsigned i = 0; i < 4; ++i) {
      nodes[i]->stop();
      simulatedPos[i] = i ? 4 : 0;
   }
}
void testHost(unsigned rate, unsigned size, bool shifted = false, bool delayedReplies = false, bool coldBoot = false) {
   resetBus(0);
   diagnosticScript(15, rate, size, shifted, delayedReplies);
   Rom rom; rom.program(0,0);
   if (delayedReplies) {
      // Exercise the real network/CPU path with automatic selection as well.
      deviceOption = "Auto";
      rom.setTitle(size == 3 ? "TOPRANKINGTENNIS" : "F1RACE");
   } else deviceOption = "DMG-07";
   if (coldBoot) {
      deviceOption = "Auto";
      rom.setTitle("F1 POLE POSITION");
      rom.enableBatteryRam();
   }
   load(rom);
   assert(!strcmp(callbacks.protocol_version,"gambatte-dmg07-1"));
   Byte *const ram = static_cast<Byte *>(retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM));
   retro_run(); // run once with no accessory
   assert(ram[0xF1] == 0x5A);
   ram[0xF1] = 0x99;
   if (coldBoot) checkBatteryRam(true);
   latencyOption = size == 1 ? "standard" : "optimized";
   unsigned const beforeLatency = latencyReads;
   callbacks.start(0,sendFn,poll);
   assert(latencyReads == beforeLatency + 1);
   // Changing the selected mode mid-room must not re-read it.
   latencyOption = size == 1 ? "optimized" : "standard";
   for (unsigned i = 1; i < 4; ++i) {
      assert(callbacks.connected(ids[i]));
      nodes[i]->startClient();
   }
   assert(!callbacks.connected(11));
   waitDone(0,0);
   assert(ram[0xF1] == (coldBoot ? 0x5A : 0x99));
   if (coldBoot) checkBatteryRam(false);
   assert(groupPackets >= 3*3);
   // A frontend option edit while the room is active must not change its
   // registered protocol, and reset must not send outside retro_run.
   unsigned const registered = registrationCount;
   deviceOption = "Link Cable";
   nextOptionUpdate = true;
   retro_run();
   assert(registrationCount == registered);
   assert(latencyReads == beforeLatency + 1);
   assert(!strcmp(callbacks.protocol_version,"gambatte-dmg07-1"));
   deviceOption = "DMG-07";
   unsigned const sent = sentPackets;
   // Exercise actual state loading in one room, reset in the others.
   if (size == 3) {
      std::vector<Byte> state(retro_serialize_size());
      assert(!state.empty());
      assert(retro_serialize(&state[0], state.size()));
      ram[0xF1] = 0xEE;
      assert(retro_unserialize(&state[0], state.size()));
      assert(ram[0xF1] == 0x99);
   } else {
      retro_reset();
      if (coldBoot) checkBatteryRam(false);
   }
   assert(sentPackets == sent);
   // The state discontinuity is handled in the next retro_run. Do not feed stale
   // queued normal packets back to stopped scripted peers.
   retro_run();
   assert(sawAbortMessage && sentPackets > sent);
   callbacks.stop();
   retro_unload_game();
}
void testClient(bool coldBoot = false) {
   resetBus(1);
   diagnosticScript(3, coldBoot ? 0 : 0x28, 4);
   Rom rom; rom.program(4,1);
   if (coldBoot) {
      deviceOption = "Auto";
      rom.setTitle("F1 POLE POSITION");
      rom.enableBatteryRam();
   }
   else deviceOption = "DMG-07";
   load(rom);
   Byte *const ram = static_cast<Byte *>(retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM));
   retro_run();
   assert(ram[0xF1] == 0x5A);
   ram[0xF1] = 0x99;
   if (coldBoot) checkBatteryRam(true);
   assert(!strcmp(callbacks.protocol_version,"gambatte-dmg07-1"));
   host.startHost();
   assert(host.connect(ids[1]));
   startingClient = true;
   latencyOption = NULL; // default optimized
   unsigned const beforeLatency = latencyReads;
   callbacks.start(ids[1],sendFn,poll);
   assert(latencyReads == beforeLatency + 1);
   startingClient = false;
   assert(sentPackets == 0); // Hello is sent on the first retro_run
   waitDone(4,1);
   assert(ram[0xF1] == (coldBoot ? 0x5A : 0x99));
   if (coldBoot) checkBatteryRam(false);
   assert(!sawAbortMessage);
   assert(sentPackets > 0 && latencyReads == beforeLatency + 1);
   // A frontend may report the lost host via disconnected() before stop().
   callbacks.disconnected(0);
   // check_traces.py supplies a valid explicit file in some runs. Verify
   // buffered rows are visible immediately, before stop() or unload().
   const char *path = getenv("DMG07_WIRE_TRACE_FILE");
   if (path && *path) {
      FILE *trace = fopen(path, "r");
      if (trace) {
         char line[256];
         assert(fgets(line, sizeof line, trace)); // header
         assert(fgets(line, sizeof line, trace)); // first clock round
         fclose(trace);
      }
   }
   unsigned const sent = sentPackets;
   retro_run();
   assert(sentPackets == sent);
   callbacks.stop();
   retro_unload_game();
}
void checkSelection(const char *option, const char *title, bool dmg07,
                    Byte pad = 0, bool cgbFlag = false) {
   deviceOption = option;
   Rom rom;
   rom.setTitle(title, pad, cgbFlag);
   load(rom);
   assert(!strcmp(callbacks.protocol_version,
                  dmg07 ? "gambatte-dmg07-1" : "gambatte-hb-link-6"));
   retro_unload_game();
}
void testAutoSelection() {
   using gambatte::isDmg07Game;
   using gambatte::dmg07_games;
   // Every listed identifier must match as both a NUL- and space-padded
   // 16-byte field; include exact 16-byte titles and leading spaces.
   for (size_t i = 0; i < sizeof(dmg07_games) / sizeof(dmg07_games[0]); ++i) {
      checkSelection("Auto", dmg07_games[i], true);
      Rom rom;
      rom.setTitle(dmg07_games[i], ' ');
      assert(isDmg07Game(&rom.bytes[0], rom.bytes.size()));
   }
   checkSelection("Auto", "FACEBALL 2000", true, ' ');
   checkSelection("Auto", "F1RACE", true, 0, true); // unchanged title, CGB flag
   checkSelection("Auto", "POKEMON RED", false);
   checkSelection("Auto", "GAUNTLET II", false);
   checkSelection("Auto", "MICRO MACHINES", false);
   checkSelection("Auto", "HIT THE ICE", false);
   checkSelection("Auto", "4PLAYERGBDK?", false); // shared local-only header
   checkSelection("Auto", "TRAX2", false);
   checkSelection("Auto", "TRAX DX", false);
   checkSelection("Auto", "TRAXX", false);
   checkSelection("Auto", "TRAX ", true);
   checkSelection("Auto", "TRAX  X", false);
   checkSelection("Auto", "TRAX", true);
   checkSelection("Link Cable", "F1RACE", false);
   checkSelection("DMG-07", "DMG07NETTEST", true);
   checkSelection("unknown option", "F1RACE", false);
   checkSelection(NULL, "TOTSUGEKI TANK", true); // frontend missing variable
   checkSelection(NULL, "POKEMON BLUE", false);
   Rom rom;
   rom.setTitle("TRAX");
   rom.bytes[0x13A] = 'X'; // non-padding after embedded NUL must not match
   assert(!isDmg07Game(&rom.bytes[0], rom.bytes.size()));
   assert(!isDmg07Game(NULL, 0x150));
   assert(!isDmg07Game(&rom.bytes[0], 0x14F));
   deviceOption = "DMG-07";
}
void testClassicSelection() {
   resetBus(0);
   deviceOption = "Auto";
   classicTest = true;
   rounds.clear();
   for (unsigned i = 0; i < 8; ++i) {
      Round r = {{static_cast<Byte>(0x40+i),0,0,0},
                 {static_cast<Byte>(0xA0+i),0,0,0}};
      rounds.push_back(r);
   }
   endRound = rounds.size();
   Rom rom; rom.program(0,0,true);
   rom.setTitle("POKEMON RED");
   load(rom);
   assert(!strcmp(callbacks.protocol_version,"gambatte-hb-link-6"));
   callbacks.start(0,sendFn,poll);
   assert(callbacks.connected(ids[1]));
   assert(!callbacks.connected(ids[2]));
   waitDone(0,0);
   assert(classicReplies == endRound);
   callbacks.stop();
   retro_unload_game();
}
}

int main(int argc, char **argv) {
   assert(argc == 1 || argc == 2);
   if (argc == 2) systemDir = argv[1];
   retro_set_environment(env);
   retro_set_video_refresh(video);
   retro_set_audio_sample_batch(audio);
   retro_set_input_poll(inputPoll);
   retro_set_input_state(inputState);
   retro_init();
   assert(registrationCount == 0);
   testAutoSelection();
   puts("PASS: automatic DMG-07 title selection, regional aliases, exact matching, overrides and reloads");
   testHost(0x28,4);
   testHost(0xFF,1,true);
   testHost(0x28,4,false,true);
   testHost(0x85,3,false,true);
   puts("PASS: delayed three-byte handshake and automatic tennis selection through real CPU and netpacket");
   puts("PASS: observed F-1 Race delayed replies through real host CPU and netpacket");
   puts("PASS: real Libretro host CPU, three remote peers, grouped traffic, reset and state load");
   testClient();
   puts("PASS: real Libretro client CPU against a scripted host, including host loss");
   testHost(0,4,false,true,true);
   testClient(true);
   puts("PASS: boot-sensitive title restarts once on host/client admission; SRAM retained; normal games do not reset");
   testClassicSelection();
   puts("PASS: classic protocol, two-player limit and legacy serial bytes restored on reload");
   retro_deinit();
   puts("DMG-07 Libretro integration: all tests passed");
}
