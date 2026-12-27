/* Standalone byte-level protocol tests. No game ROM or network required. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "../../libgambatte/libretro/dmg07_hub.h"
#include <assert.h>
#include <stdio.h>

using gambatte::Dmg07Hub;
typedef Dmg07Hub::Byte Byte;

static void send(Dmg07Hub &hub, Byte a, Byte b, Byte c, Byte d, Byte armed) {
   const Byte replies[4] = {a, b, c, d};
   hub.advance(replies, armed);
}

static void expect(Dmg07Hub const &hub, Byte a, Byte b, Byte c, Byte d) {
   Byte actual[4];
   hub.output(actual);
   assert(actual[0] == a && actual[1] == b && actual[2] == c && actual[3] == d);
}

static void broadcast(Dmg07Hub const &hub, Byte x) { expect(hub, x, x, x, x); }

static void ack(Dmg07Hub &hub, Byte mask, Byte rate, Byte size) {
   broadcast(hub, 0xFE);
   send(hub, 0x88, 0x88, 0x88, 0x88, mask);
   send(hub, 0x88, 0x88, 0x88, 0x88, mask);
   assert(hub.readyPorts() == (mask & hub.ports()));
   Byte status = static_cast<Byte>(hub.readyPorts() << 4);
   expect(hub, status | 1, status | 2, status | 3, status | 4);
   // A client cannot negotiate the speed or packet size.
   send(hub, rate, 0xFF, 0xFF, 0xFF, mask);
   expect(hub, status | 1, status | 2, status | 3, status | 4);
   send(hub, size, 0xFF, 0xFF, 0xFF, mask);
   assert(hub.rate() == rate && hub.packetSize() == size);
}

static void start(Dmg07Hub &hub, bool variant) {
   for (unsigned i = 0; i < 4 && hub.phase() == Dmg07Hub::Ping; ++i)
      send(hub, (i == 3 && variant) ? 0 : 0xAA, 0, 0, 0, hub.ports());
   assert(hub.phase() == Dmg07Hub::Sync);
   assert(!hub.canJoin());
   for (unsigned i = 0; i < 5; ++i) {
      broadcast(hub, 0xCC);
      send(hub, 0, 0, 0, 0, hub.ports());
   }
   assert(hub.phase() == Dmg07Hub::Data);
}

static void checkBlocks(Byte mask, Byte rate, Byte size) {
   Dmg07Hub hub;
   hub.setPorts(mask);
   ack(hub, mask, rate, size);
   start(hub, size == 1);
   assert(hub.sessionPorts() == mask);
   const unsigned rounds = 4 * size;
   for (unsigned pass = 0; pass < 3; ++pass) {
      for (unsigned round = pass == 0 ? 1 : 0; round < rounds; ++round) {
         unsigned source = round / size;
         unsigned offset = round % size;
         Byte received = pass && (mask & (1u << source))
               ? static_cast<Byte>(1 + ((source * 41 + offset + 1 + pass - 1) % 199)) : 0;
         broadcast(hub, received);
         Byte out[4];
         for (unsigned port = 0; port < 4; ++port)
            out[port] = static_cast<Byte>(1 + ((port * 41 + round + pass) % 199));
         hub.advance(out, mask);
      }
   }
   // Master can request a return to the ping phase; other ports cannot.
   for (unsigned i = 0; i < 4; ++i)
      send(hub, 0, 0xFF, 0xFF, 0xFF, mask);
   assert(hub.phase() == Dmg07Hub::Data);
   for (unsigned i = 0; i < 4; ++i)
      send(hub, i == 3 && size == 1 ? 0 : 0xFF, 0, 0, 0, mask);
   for (unsigned i = 0; i < rounds; ++i)
      send(hub, 0, 0, 0, 0, mask);
   assert(hub.phase() == Dmg07Hub::Ping && hub.canJoin());
   assert(hub.ports() == mask && hub.readyPorts() == 0);
   broadcast(hub, 0xFE);
}

static void checkJoin() {
   Dmg07Hub hub;
   hub.setPorts(3);
   ack(hub, 3, 0x28, 4);
   // The fourth slot joins without renumbering port 2.
   hub.setPorts(11);
   ack(hub, 11, 0x28, 4);
   hub.setPorts(15);
   ack(hub, 15, 0x28, 4);
   hub.setPorts(13);
   assert(hub.readyPorts() == 13);
   ack(hub, 13, 0x28, 4);
   // Port 4 stops acknowledging without transport disconnect.
   ack(hub, 5, 0x28, 4);
   start(hub, false);
   assert(hub.sessionPorts() == 5);
   hub.setPorts(15);
   assert(hub.sessionPorts() == 5);
   // Port 3 is physically removed, never re-added to active session.
   hub.setPorts(1);
   hub.setPorts(15);
   assert(hub.sessionPorts() == 1);
}

static void checkInvalidRequests() {
   Dmg07Hub hub;
   hub.setPorts(3);
   ack(hub, 3, 0x28, 0);
   for (unsigned i = 0; i < 4; ++i)
      send(hub, 0xAA, 0xAA, 0xAA, 0xAA, 3);
   assert(hub.phase() == Dmg07Hub::Ping && hub.packetSize() == 0);
   // Restart a clean ping and confirm that no client can start a session.
   hub.reset();
   ack(hub, 3, 0x28, 4);
   for (unsigned i = 0; i < 4; ++i)
      send(hub, 0, 0xAA, 0xAA, 0xAA, 3);
   assert(hub.phase() == Dmg07Hub::Ping);
   // No external clock armed on port 2 => no acknowledgement.
   hub.reset();
   ack(hub, 1, 0x28, 4);
   assert(hub.readyPorts() == 1);
}

// Observed F-1 Race exchange: the GB responds to FE one round later.
// Both clock ports stay armed, and the reply crosses an outgoing boundary.
static void checkDelayedPing() {
   Dmg07Hub hub;
   hub.setPorts(3);
   broadcast(hub, 0xFE);
   send(hub, 0, 0, 0, 0, 3);
   send(hub, 0x88, 0x88, 0, 0, 3);
   send(hub, 0x88, 0x88, 0, 0, 3);
   assert(hub.readyPorts() == 3);
   expect(hub, 0x31, 0x32, 0x33, 0x34);
   send(hub, 0x28, 0xFF, 0, 0, 3);
   broadcast(hub, 0xFE);
   send(hub, 4, 1, 0, 0, 3);
   assert(hub.rate() == 0x28 && hub.packetSize() == 4);

   // Observe two complete subsequent pings, retaining the ready bits
   // even at the status immediately after FE.
   for (unsigned i = 0; i < 2; ++i) {
      expect(hub, 0x31, 0x32, 0x33, 0x34);
      send(hub, 0x88, 0x88, 0, 0, 3);
      expect(hub, 0x31, 0x32, 0x33, 0x34);
      send(hub, 0x88, 0x88, 0, 0, 3);
      send(hub, 0x28, 0xFF, 0, 0, 3);
      send(hub, 4, 1, 0, 0, 3);
      assert(hub.readyPorts() == 3);
   }

   // Actual start begins at position 1. Its fourth AA/00 is sampled with
   // the first CC at the next ping boundary, rather than with another FE.
   assert(hub.phasePosition() == 1);
   for (unsigned i = 0; i < 3; ++i) {
      expect(hub, 0x31, 0x32, 0x33, 0x34);
      send(hub, 0xAA, 0x88, 0, 0, 3);
   }
   assert(hub.phase() == Dmg07Hub::Sync);
   broadcast(hub, 0xCC);
   send(hub, 0, 4, 0, 0, 3);
   for (unsigned i = 0; i < 4; ++i) {
      broadcast(hub, 0xCC);
      send(hub, 0xAA, 0x88, 0, 0, 3);
   }
   assert(hub.phase() == Dmg07Hub::Data && hub.phasePosition() == 1);
   assert(hub.sessionPorts() == 3);
   assert(hub.nextDelayCycles() == 5113u);

   // A client that stops acknowledging loses its ready bit, even while
   // its physical port is connected and its serial register stays armed.
   hub.reset();
   ack(hub, 3, 0x28, 4);
   ack(hub, 1, 0x28, 4);
   for (unsigned i = 0; i < 2; ++i) {
      send(hub, 0x88, 0x88, 0, 0, 3);
      send(hub, 0x88, 0x88, 0, 0, 3);
      send(hub, 0x28, 0, 0, 0, 3);
      send(hub, 4, 0, 0, 0, 3);
   }
   send(hub, 0x88, 0, 0, 0, 3);
   send(hub, 0x88, 0, 0, 0, 3);
   assert(hub.readyPorts() == 1);
}

static void checkTiming() {
   Dmg07Hub hub;
   hub.setPorts(3);
   ack(hub, 3, 0x28, 4);
   start(hub, false);
   assert(hub.nextDelayCycles() == 5113u); // F-1 Race byte spacing.
   for (unsigned i = 1; i < 16; ++i) send(hub, 0, 0, 0, 0, 3);
   assert(hub.nextDelayCycles() == 28605u); // F-1 Race packet gap.
   send(hub, 0, 0, 0, 0, 3);
   assert(hub.nextDelayCycles() == 5113u);
   hub.reset();
   ack(hub, 3, 0xFF, 1);
   start(hub, true);
   assert(hub.nextDelayCycles() == 10846u); // Trax byte spacing.
   for (unsigned i = 1; i < 4; ++i) send(hub, 0, 0, 0, 0, 3);
   assert(hub.nextDelayCycles() == 101624u); // Trax packet gap.
   send(hub, 0, 0, 0, 0, 3);
   assert(hub.nextDelayCycles() == 10846u);
}

// Regression: the first real contribution follows the final sync marker.
// Do not forward the discarded handshake byte as the name/identity data.
static void checkAlignedData() {
   Dmg07Hub hub;
   hub.setPorts(3);
   ack(hub, 3, 0x28, 4);
   for (unsigned i = 0; i < 4; ++i)
      send(hub, 0xAA, 0, 0, 0, 3);
   for (unsigned i = 0; i < 4; ++i)
      send(hub, 0xAA, 0x88, 0, 0, 3);
   broadcast(hub, 0xCC);
   send(hub, 0xAA, 0x88, 0, 0, 3);
   assert(hub.phase() == Dmg07Hub::Data && hub.phasePosition() == 1);
   Byte group[Dmg07Hub::MaxGroupSize];
   unsigned collect = 0;
   uint32_t spacing = 0, after = 0;
   assert(hub.previewDataGroup(group, collect, spacing, after) == 15);
   assert(collect == 4 && spacing == 5113u && after == 28605u);
   for (unsigned i = 1; i < 16; ++i) {
      broadcast(hub, 0);
      send(hub, i <= 4 ? 0x10 : 0, i <= 4 ? 0x10 : 0, 0, 0, 3);
   }
   assert(hub.phasePosition() == 0);
   const Byte a[] = {0x90, 0x91, 0x08, 0x92};
   const Byte b[] = {0xA7, 0xA8, 0x00, 0xA9};
   for (unsigned i = 0; i < 16; ++i) {
      broadcast(hub, i < 8 ? 0x10 : 0);
      send(hub, i > 0 && i <= 4 ? a[i-1] : 0, i > 0 && i <= 4 ? b[i-1] : 0, 0, 0, 3);
   }
   assert(hub.previewDataGroup(group, collect, spacing, after) == 16);
   assert(collect == 5);
   for (unsigned i = 0; i < 16; ++i) {
      const Byte value = i < 4 ? a[i] : i < 8 ? b[i-4] : 0;
      assert(group[i] == value);
      broadcast(hub, value);
      send(hub, 0, 0, 0, 0, 3);
   }
}

// Real Top Ranking Tennis capture: FE gets SIZE on the following clock
// and the master requests start on the status clocks. The first three
// payload bytes after the final CC contain the GB's identity and two zeros.
static void checkThreeByteTransfer() {
   Dmg07Hub hub;
   hub.setPorts(15);
   send(hub, 0, 0, 0, 0, 15);
   send(hub, 0x88, 0x88, 0x88, 0x88, 15);
   send(hub, 0x88, 0x88, 0x88, 0x88, 15);
   send(hub, 0x85, 0x85, 0x85, 0x85, 15);
   send(hub, 3, 3, 3, 3, 15);
   assert(hub.readyPorts() == 15 && hub.rate() == 0x85 && hub.packetSize() == 3);
   for (unsigned i = 0; i < 3; ++i) {
      expect(hub, 0xF1, 0xF2, 0xF3, 0xF4);
      send(hub, 0xAA, 0x88, 0x88, 0x88, 15);
   }
   for (unsigned i = 0; i < 5; ++i) {
      broadcast(hub, 0xCC);
      send(hub, i % 4 ? 0xAA : 0, 0x85, 0x85, 0x85, 15);
   }
   Byte group[Dmg07Hub::MaxGroupSize];
   unsigned collect = 0;
   uint32_t spacing = 0, after = 0;
   assert(hub.previewDataGroup(group, collect, spacing, after) == 11);
   assert(collect == 3 && spacing == 7759u && after == 9366u);
   for (unsigned i = 1; i < 12; ++i) {
      broadcast(hub, 0);
      send(hub, i == 1 ? 1 : 0, i == 1 ? 2 : 0,
            i == 1 ? 3 : 0, i == 1 ? 4 : 0, 15);
   }
   for (unsigned i = 0; i < 12; ++i) {
      broadcast(hub, i % 3 == 0 ? static_cast<Byte>(1 + i/3) : 0);
      send(hub, i == 1 ? 0x1F : 0, i == 1 ? 0x2F : 0,
            i == 1 ? 0x3F : 0, i == 1 ? 0x4F : 0, 15);
   }
   assert(hub.previewDataGroup(group, collect, spacing, after) == 12);
   assert(collect == 4 && hub.nextDelayCycles() == 9366u);
   for (unsigned i = 0; i < 12; ++i)
      assert(group[i] == (i % 3 == 0 ? 0x1F + (i/3)*0x10 : 0));
}

// Exercise every legal rate and nonzero packet size. Compare the announced
// group with byte-by-byte execution, including a return to discovery at
// varying offsets. This checks model consistency, not hardware timings.
static void checkEveryRateAndSize() {
   for (unsigned size = 1; size <= 255; ++size) {
      for (unsigned rate = 0; rate <= 255; ++rate) {
         Dmg07Hub hub;
         hub.setPorts(15);
         ack(hub, 15, rate, size);
         start(hub, false);

         unsigned round = 0;
         const unsigned stopAt = (rate * 13 + size * 5) % (4 * size);
         while (hub.phase() == Dmg07Hub::Data) {
            Byte group[Dmg07Hub::MaxGroupSize];
            unsigned collect = 0;
            uint32_t spacing = 0, after = 0;
            unsigned const count = hub.previewDataGroup(group, collect, spacing, after);
            assert(count && count <= Dmg07Hub::MaxGroupSize);
            assert(collect && collect <= count);
            for (unsigned i = 0; i < count; ++i, ++round) {
               broadcast(hub, group[i]);
               if (i) assert(hub.nextDelayCycles() == spacing);
               Byte const master = round >= stopAt && round < stopAt + 4
                     ? 0xFF : static_cast<Byte>(round % 241);
               send(hub, master, (round + 1) % 241,
                     (round + 17) % 241, (round + 32) % 241, 15);
               if (i + 1 < count) assert(hub.phase() == Dmg07Hub::Data);
            }
            assert(hub.nextDelayCycles() == after);
            assert(round <= 8 * size + 8);
         }
         assert(hub.phase() == Dmg07Hub::Ping);
      }
   }
}

int main() {
   for (unsigned mask = 1; mask < 16; mask += 2) {
      checkBlocks(static_cast<Byte>(mask), 0x28, 4);
      checkBlocks(static_cast<Byte>(mask), 0xFF, 1);
      checkBlocks(static_cast<Byte>(mask), 0x85, 3);
      checkBlocks(static_cast<Byte>(mask), 0x00, 4);
   }
   // RATE zero is legal; its measured reference cadence is not the generic
   // fallback. The data group contains four contributions of four bytes.
   {
      Dmg07Hub hub;
      hub.setPorts(15);
      ack(hub, 15, 0, 4);
      start(hub, false);
      Byte group[Dmg07Hub::MaxGroupSize];
      unsigned collect = 0;
      uint32_t spacing = 0, after = 0;
      assert(hub.previewDataGroup(group, collect, spacing, after) == 15);
      assert(spacing == 4232u && after == 8355u);
      assert(hub.nextDelayCycles() == spacing);
   }
   checkBlocks(15, 0, 255);
   checkBlocks(15, 0xAA, 0xAA);
   checkJoin();
   checkInvalidRequests();
   checkTiming();
   checkDelayedPing();
   puts("PASS: delayed reply handshake and master start across ping boundary");
   checkAlignedData();
   puts("PASS: broadcast precedes capture by one clock; complete four-byte payloads");
   checkThreeByteTransfer();
   puts("PASS: delayed three-byte handshake, cadence, and four-port payloads");
   checkEveryRateAndSize();
   puts("PASS: all 65,280 RATE/SIZE pairs: group contents, cadence and restart consistency");
   puts("DMG-07 hub: all tests passed");
}
