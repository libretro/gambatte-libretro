/* Standalone deterministic transport tests. No frontend or real sockets. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "../../libgambatte/libretro/dmg07_transport.h"
#include <assert.h>
#include <stdio.h>
#include <deque>
#include <vector>

using gambatte::Dmg07Hub;
using gambatte::Dmg07Transport;
using gambatte::Dmg07PacketSink;
typedef Dmg07Hub::Byte Byte;
typedef Dmg07Hub::Ports Ports;

static const uint16_t ids[4] = {0, 19, 7, 401};

struct Message {
   unsigned src, dst, due;
   std::vector<Byte> bytes;
};

struct Bus {
   Dmg07Transport *nodes[4];
   std::deque<Message> link[4][4];
   std::vector<Message> history;
   unsigned clock, rng, rejected, counts[7];
   explicit Bus(unsigned seed) : clock(0), rng(seed), rejected(0) {
      memset(nodes, 0, sizeof nodes);
      memset(counts, 0, sizeof counts);
   }
   unsigned random() {
      rng = rng * 1664525u + 1013904223u;
      return rng >> 16;
   }
   void send(unsigned src, uint16_t recipient, const Byte *p, size_t n) {
      unsigned dst = 0;
      while (dst < 4 && ids[dst] != recipient) ++dst;
      assert(dst < 4 && src != dst && n >= 12 && p[3] <= 6);
      Message m;
      m.src = src; m.dst = dst;
      m.due = clock + 1 + random() % 9;
      m.bytes.assign(p, p + n);
      link[src][dst].push_back(m);
      history.push_back(m);
      ++counts[p[3]];
   }
   void pump() {
      ++clock;
      for (unsigned src = 0; src < 4; ++src)
         for (unsigned dst = 0; dst < 4; ++dst) {
            std::deque<Message> &q = link[src][dst];
            if (q.empty() || q.front().due > clock) continue;
            Message m = q.front();
            q.pop_front();
            assert(nodes[dst]);
            if (!nodes[dst]->receive(ids[src], &m.bytes[0], m.bytes.size()))
               ++rejected;
         }
   }
   void drain() {
      for (unsigned i = 0; i < 1000; ++i) {
         bool pending = false;
         for (unsigned a = 0; a < 4; ++a)
            for (unsigned b = 0; b < 4; ++b)
               pending |= !link[a][b].empty();
         if (!pending) return;
         pump();
      }
      assert(false);
   }
};

struct Sink : Dmg07PacketSink {
   Bus &bus;
   unsigned port;
   Sink(Bus &b, unsigned p) : bus(b), port(p) {}
   void send(uint16_t to, const Byte *p, size_t n) { bus.send(port, to, p, n); }
};

struct Round {
   Byte out[4], in[4];
   Ports armed;
   uint32_t delay;
};

struct Reference {
   Dmg07Hub hub;
   std::vector<Round> rounds;
   explicit Reference(Ports ports) { hub.setPorts(ports); }
   void add(Byte master, Byte a, Byte b, Byte c, Ports armed) {
      Round r;
      r.delay = hub.nextDelayCycles();
      r.armed = armed;
      r.out[0] = master; r.out[1] = a; r.out[2] = b; r.out[3] = c;
      hub.output(r.in);
      hub.advance(r.out, armed);
      rounds.push_back(r);
   }
   void ping(Byte rate, Byte size) {
      add(0x88, 0x88, 0x88, 0x88, 15);
      add(0x88, 0x88, 0x88, 0x88, 15);
      add(rate, 0, 0, 0, 15);
      add(size, 0, 0, 0, 15);
   }
   void start(bool zeroEnd) {
      for (unsigned i = 0; i < 4 && hub.phase() == Dmg07Hub::Ping; ++i)
         add(i == 3 && zeroEnd ? 0 : 0xAA, 0, 0, 0, 15);
      assert(hub.phase() == Dmg07Hub::Sync);
      for (unsigned i = 0; i < 5; ++i)
         add(0, 0, 0, 0, 15);
      assert(hub.phase() == Dmg07Hub::Data);
   }
};

struct Room {
   Bus bus;
   Sink s0, s1, s2, s3;
   Dmg07Transport host, a, b, c;
   Dmg07Transport *node[4];
   unsigned waits;
   explicit Room(unsigned seed)
      : bus(seed), s0(bus,0), s1(bus,1), s2(bus,2), s3(bus,3),
        host(s0), a(s1), b(s2), c(s3), waits(0) {
      node[0] = &host; node[1] = &a; node[2] = &b; node[3] = &c;
      for (unsigned i = 0; i < 4; ++i) bus.nodes[i] = node[i];
      host.startHost();
   }
   void setup(unsigned players) {
      assert(!host.connect(0) && !host.connect(0xFFFF));
      for (unsigned port = 1; port < players; ++port) {
         assert(host.connect(ids[port]));
         assert(!host.connect(ids[port]));
         node[port]->startClient();
      }
      if (players == 4) assert(!host.connect(999));
      bus.drain();
      // The first ping was prepared before any clients could join.
      Reference solo(1);
      solo.ping(0x28, 4);
      run(solo.rounds, 1);
      assert(host.hostPorts() == (1u << players) - 1);
      for (unsigned port = 1; port < players; ++port)
         assert(node[port]->portIndex() == static_cast<int>(port));
      assert(bus.rejected == 0);
   }
   bool step(unsigned port, Round const &r) {
      Dmg07Transport &t = *node[port];
      Byte in = 0xE7;
      if (t.nextDelay()) assert(t.nextDelay() == r.delay);
      Dmg07Transport::Step result = t.exchange(r.out[port], (r.armed & (1 << port)) != 0, in);
      assert(!t.failed());
      if (result == Dmg07Transport::Waiting) {
         assert(in == 0xE7);
         ++waits;
         return false;
      }
      assert(result == Dmg07Transport::Clocked);
      assert(in == r.in[port]);
      return true;
   }
   void run(std::vector<Round> const &rounds, Ports mask,
            unsigned begin = 0, unsigned end = 0) {
      if (!end) end = static_cast<unsigned>(rounds.size());
      unsigned pos[4] = {begin, begin, begin, begin};
      for (unsigned tries = 0; tries < (end - begin + 1) * 200; ++tries) {
         bus.pump();
         bool done = true;
         for (unsigned port = 0; port < 4; ++port) {
            if (!(mask & (1 << port)) || pos[port] == end) continue;
            done = false;
            // Each virtual machine runs at a different, varying wall-clock rate.
            unsigned budget = bus.random() % 4;
            while (budget-- && pos[port] < end) {
               if (!step(port, rounds[pos[port]])) break;
               ++pos[port];
            }
         }
         if (done) { bus.drain(); return; }
      }
      assert(false && "transport failed to make progress");
   }
};

// Fresh reference initialized to match the host's solo first ping.
static void initRef(Reference &r, Ports mask, Byte rate, Byte size, bool zeroEnd) {
   r.hub.setPorts(1);
   r.ping(0x28, 4);
   r.rounds.clear();
   r.hub.setPorts(mask);
   r.ping(rate, size);
   r.start(zeroEnd);
   // The final CC occupies position zero, without collecting its reply.
   // Test the short initial plan before ordinary full-sized groups.
   for (unsigned i = 1; i < 4u * size; ++i)
      r.add(0,0,0,0,mask);
   assert(r.hub.phasePosition() == 0);
}

static void compare(unsigned players, Byte rate, Byte size, bool zeroEnd, unsigned seed) {
   Ports mask = static_cast<Ports>((1u << players) - 1);
   Room room(seed);
   room.setup(players);
   Reference r(1);
   initRef(r, mask, rate, size, zeroEnd);
   room.run(r.rounds, mask);
   assert(room.host.hostPhase() == Dmg07Hub::Data);
   assert(room.host.hostSessionPorts() == mask);
   unsigned start = static_cast<unsigned>(r.rounds.size());
   unsigned groups = 5, rounds = 4 * size * groups;
   unsigned sentGroups = room.bus.counts[Dmg07Transport::Group];
   unsigned sentReplies = room.bus.counts[Dmg07Transport::Reply];
   for (unsigned i = 0; i < rounds; ++i) {
      Ports armed = static_cast<Ports>(i % 5 == 0 ? 0xB : 0xF);
      r.add(static_cast<Byte>(0x10 + i % 101), static_cast<Byte>(0x20 + i % 119),
            static_cast<Byte>(0x40 + i % 61), static_cast<Byte>(0x80 + i % 87), armed);
   }
   room.run(r.rounds, mask, start);
   assert(room.bus.counts[Dmg07Transport::Group] - sentGroups == groups * (players - 1));
   assert(room.bus.counts[Dmg07Transport::Reply] - sentReplies == groups * (players - 1));
   if (players > 1) assert(room.waits);
   // Start a stop command across a group boundary, then trigger a short
   // final prefix (for SIZE > 2 this prefix is shorter than one contribution).
   start = static_cast<unsigned>(r.rounds.size());
   unsigned group = 4 * size;
   for (unsigned i = 0; i < group - 2; ++i) r.add(0x11, 0x22, 0x33, 0x44, 15);
   for (unsigned i = 0; i < 4; ++i)
      r.add(i == 3 && zeroEnd ? 0 : 0xFF, 0x22, 0x33, 0x44, 15);
   unsigned guard = 0;
   while (r.hub.phase() == Dmg07Hub::Data && guard++ < group + 1)
      r.add(0x11, 0x22, 0x33, 0x44, 15);
   assert(r.hub.phase() == Dmg07Hub::Ping);
   r.ping(rate, size);
   room.run(r.rounds, mask, start);
   assert(room.host.hostPhase() == Dmg07Hub::Ping);
   assert(room.host.hostReadyPorts() == mask);
   assert(room.bus.rejected == 0);
}

// A deliberately stalled client proves the host does not need its data
// during the current group, but must wait at the next group boundary.
static void stalledClient() {
   Room room(42);
   room.setup(4);
   Reference r(1);
   initRef(r, 15, 0x28, 4, false);
   room.run(r.rounds, 15);
   unsigned start = static_cast<unsigned>(r.rounds.size());
   for (unsigned i = 0; i < 32; ++i)
      r.add(0x10 + i, 0x40 + i, 0x60 + i, 0x80 + i, 15);
   for (unsigned i = 0; i < 16; ++i) assert(room.step(0, r.rounds[start + i]));
   for (unsigned i = 0; i < 5; ++i)
      for (unsigned p = 1; p < 3; ++p) assert(room.step(p, r.rounds[start + i]));
   room.bus.drain();
   assert(!room.step(0, r.rounds[start + 16]));
   assert(room.host.nextDelay() == r.rounds[start + 16].delay);
   for (unsigned i = 0; i < 5; ++i) assert(room.step(3, r.rounds[start + i]));
   room.bus.drain();
   assert(room.step(0, r.rounds[start + 16]));
   // The next group is already queued even though the clients have not
   // finished clocking the first group locally.
   for (unsigned i = 5; i < 16; ++i)
      for (unsigned p = 1; p < 4; ++p) assert(room.step(p, r.rounds[start + i]));
   for (unsigned i = 16; i < 32; ++i) {
      for (unsigned p = 1; p < 4; ++p) assert(room.step(p, r.rounds[start + i]));
      if (i != 16) assert(room.step(0, r.rounds[start + i]));
   }
   room.bus.drain();
   assert(room.bus.rejected == 0);
}

// Loss of a known connection (as distinct from a delayed packet).
static void disconnectAndRejoin() {
   Room room(9);
   room.setup(4);
   Reference r(1);
   initRef(r, 15, 0x28, 4, false);
   room.run(r.rounds, 15);
   unsigned start = static_cast<unsigned>(r.rounds.size());
   for (unsigned i = 0; i < 16; ++i) r.add(0x11, 0x22, 0x33, 0x44, 0xB);
   for (unsigned i = 0; i < 16; ++i) assert(room.step(0, r.rounds[start+i]));
   for (unsigned p = 1; p < 4; p += 2)
      for (unsigned i = 0; i < 16; ++i) assert(room.step(p, r.rounds[start+i]));
   room.bus.drain();
   assert(!room.host.connect(999));
   room.host.disconnect(ids[2]);
   room.b.disconnect(0);
   room.bus.drain();
   assert(room.host.hostPorts() == 0xB);
   assert(room.c.portIndex() == 3);
   assert(!room.host.connect(ids[2]));
   r.hub.setPorts(0xB);
   start = static_cast<unsigned>(r.rounds.size());
   for (unsigned i = 0; i < 4; ++i) r.add(0xFF, 0x22, 0, 0x44, 0xB);
   while (r.hub.phase() == Dmg07Hub::Data)
      r.add(0x11, 0x22, 0, 0x44, 0xB);
   room.run(r.rounds, 0xB, start);
   assert(room.host.hostPhase() == Dmg07Hub::Ping);
   // Keep the new client out of the already announced FE ping; admit it
   // at the following discovery boundary in the same fixed slot.
   assert(room.host.connect(ids[2]));
   room.b.startClient();
   room.bus.drain();
   start = static_cast<unsigned>(r.rounds.size());
   r.ping(0x28, 4);
   room.run(r.rounds, 0xB, start);
   assert(room.host.hostPorts() == 15 && room.b.portIndex() == 2);
   r.hub.setPorts(15);
   start = static_cast<unsigned>(r.rounds.size());
   r.ping(0x28, 4);
   room.run(r.rounds, 15, start);
   assert(room.host.hostReadyPorts() == 15);
   assert(room.bus.rejected == 0);
}

// An unusual shifted ACK pair can make the ping-to-sync delay depend
// on the master's fourth byte rather than on the slot counter.
static void dynamicPeriod() {
   Room room(53);
   room.setup(3);
   Reference r(1);
   r.ping(0x28, 4);
   r.rounds.clear();
   r.hub.setPorts(7);
   r.ping(0x28, 4);
   r.add(0, 0, 0, 0, 7);
   r.add(0, 0, 0, 0, 7);
   r.add(0x88, 0x88, 0x88, 0, 7);
   r.add(0x88, 0x88, 0x88, 0, 7);
   r.add(0x28, 0, 0, 0, 7);
   r.add(4, 0, 0, 0, 7);
   for (unsigned i = 0; i < 3; ++i) r.add(0xAA, 0, 0, 0, 7);
   assert(r.hub.singleAfterHint() == 0);
   r.add(0xAA, 0, 0, 0, 7);
   assert(r.hub.phase() == Dmg07Hub::Sync);
   for (unsigned i = 0; i < 5; ++i) r.add(0, 0, 0, 0, 7);
   room.run(r.rounds, 7);
   assert(room.host.hostPhase() == Dmg07Hub::Data);
   assert(room.bus.rejected == 0);
}

static void invalidAndAbort() {
   Room room(77);
   room.setup(2);
   Message last = room.bus.history.back();
   assert(last.src == 0 && last.dst == 1 && last.bytes[3] == Dmg07Transport::Single);
   std::vector<Byte> bad = last.bytes;
   assert(!room.a.receive(0, &bad[0], bad.size())); // duplicate sequence
   assert(!room.a.receive(ids[2], &bad[0], bad.size()));
   assert(!room.a.receive(0, &bad[0], 11));
   ++bad[8]; // next sequence, still invalid token/length/period
   bad[4] ^= 0x7F;
   assert(!room.a.receive(0, &bad[0], bad.size()));
   bad[4] ^= 0x7F;
   assert(!room.a.receive(0, &bad[0], bad.size() - 1));
   memset(&bad[16], 0, 4);
   assert(!room.a.receive(0, &bad[0], bad.size()));
   room.a.abort();
   room.bus.drain();
   assert(room.a.failed() && room.host.failed());
   assert(room.a.failure() == Dmg07Transport::LocalAbort);
   assert(room.host.failure() == Dmg07Transport::PeerAbort);
   Byte in = 0xE7;
   assert(room.host.nextDelay() == 0 && room.a.nextDelay() == 0);
   assert(room.host.exchange(0x88, true, in) == Dmg07Transport::NoClock && in == 0xE7);
   assert(room.a.exchange(0x88, true, in) == Dmg07Transport::NoClock && in == 0xE7);
}

static std::vector<Dmg07Transport::DiscoveryRound> observed;
static void capture(Dmg07Transport::DiscoveryRound const &r) {
   observed.push_back(r);
}

static void traceDiscovery() {
   Room room(31);
   room.setup(2);
   Reference r(1);
   r.ping(0x28,4);
   r.rounds.clear();
   r.hub.setPorts(3);
   r.add(0x88,0x88,0,0,3);
   // A real unarmed remote SB value is visible in the diagnostic, but must
   // NOT count as a second acknowledgement.
   r.add(0x88,0x88,0,0,1);
   r.add(0x28,0x99,0,0,3);
   r.add(4,0x66,0,0,3);
   observed.clear();
   room.host.setDiscoveryTrace(capture);
   room.run(r.rounds,3);
   room.host.setDiscoveryTrace(0);
   assert(observed.size() == 4);
   assert(observed[0].toGb[0] == 0xFE && observed[0].toGb[1] == 0xFE);
   assert(observed[1].fromGb[1] == 0x88 && observed[1].armed == 1);
   assert(observed[1].readyAfter == 1 && observed[2].toGb[1] == 0x12);
   assert(observed[3].rate == 0x28 && observed[3].size == 4);
}
static std::vector<Dmg07Transport::WireRound> wireHost, wireClient;
static void captureHostWire(Dmg07Transport::WireRound const &r) { wireHost.push_back(r); }
static void captureClientWire(Dmg07Transport::WireRound const &r) { wireClient.push_back(r); }

static void traceDataWire() {
   Room room(37);
   room.setup(2);
   Reference r(1);
   initRef(r, 3, 0x28, 4, false);
   room.run(r.rounds, 3);
   unsigned start = static_cast<unsigned>(r.rounds.size());
   for (unsigned i = 0; i < 32; ++i)
      r.add(static_cast<Byte>(0x10+i),static_cast<Byte>(0x40+i),0,0,i == 5 ? 1 : 3);
   wireHost.clear();
   wireClient.clear();
   room.host.setWireTrace(captureHostWire);
   room.a.setWireTrace(captureClientWire);
   room.run(r.rounds, 3, start);
   room.host.setWireTrace(0);
   room.a.setWireTrace(0);
   assert(wireHost.size() == 32 && wireClient.size() == 32);
   for (unsigned i = 0; i < 32; ++i) {
      Dmg07Transport::WireRound const &h = wireHost[i], &c = wireClient[i];
      assert(h.sequence == c.sequence && h.offset == c.offset && h.offset == i % 16);
      assert(h.count == 16 && h.collect == 5 && h.port == 1 && c.port == 2);
      assert(h.kind == Dmg07Transport::Group && c.kind == h.kind);
      assert(h.hostPhase == Dmg07Hub::Data && c.hostPhase == -1);
      assert(h.period == c.period && h.toGb == c.toGb && h.toGb == r.rounds[start+i].in[0]);
      // A byte outside collect is logged even if unarmed, without being sent.
      assert(h.fromGb == 0x10+i && c.fromGb == 0x40+i);
      assert(h.armed && c.armed == (i != 5));
   }
}

int main() {
   for (unsigned players = 1; players <= 4; ++players) {
      compare(players, 0x28, 4, false, players * 31);
      compare(players, 0xFF, 1, true, players * 41);
      compare(players, 0x85, 3, false, players * 53);
      compare(players, 0x00, 4, false, players * 59);
   }
   compare(4, 17, 255, false, 89);
   puts("PASS: 1-4 independent ports, F-1 Race / Trax / Top Ranking Tennis cadence, max size, grouped data, restart");
   stalledClient();
   puts("PASS: delayed group reply blocks only the next required group");
   disconnectAndRejoin();
   puts("PASS: disconnect, fixed slots, rejoin at discovery boundary");
   dynamicPeriod();
   puts("PASS: dynamic ping-to-sync clock boundary");
   invalidAndAbort();
   puts("PASS: malformed/stale packets and session abort");
   traceDiscovery();
   puts("PASS: discovery trace preserves actual unarmed SB without acknowledging it");
   traceDataWire();
   puts("PASS: both ports trace every data byte, including samples outside collected prefix");
   puts("DMG-07 group transport: all tests passed");
}
