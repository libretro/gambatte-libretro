/* Deterministic unit tests for the libretro clock adapter, independent of
 * the frontend and sockets. Use a fake monotonic clock to test timeouts. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "dmg07_netpacket.h"
#include <assert.h>
#include <stdio.h>
#include <deque>
#include <vector>

using gambatte::Dmg07Netpacket;
using gambatte::Dmg07Transport;
using gambatte::Dmg07PacketSink;
typedef unsigned char Byte;

namespace {
unsigned long elapsed;
unsigned polls, sends, sleeps;
bool expectedOptimized;
Dmg07Netpacket *device;
bool stopOnSend, stopOnPoll, dropPackets;
std::deque<std::vector<Byte> > toHost, toClient;
unsigned remoteRounds;

unsigned long now() { return elapsed; }
void sleep(long us, bool optimized) {
   assert(optimized == expectedOptimized);
   assert(us > 0);
   ++sleeps;
   // 200 us nominal; this artificial clock moves by 10 ms per sleep.
   elapsed += 10;
}
void RETRO_CALLCONV sendFn(int flags, const void *buf, size_t n, uint16_t dst) {
   assert(flags == (RETRO_NETPACKET_RELIABLE | RETRO_NETPACKET_FLUSH_HINT));
   assert(dst == 51 || dst == 0);
   ++sends;
   if (stopOnSend) { device->stop(); return; }
   const Byte *p = static_cast<const Byte *>(buf);
   toClient.push_back(std::vector<Byte>(p, p+n));
}

struct Sink : Dmg07PacketSink {
   void send(uint16_t dst, const Byte *p, size_t n) {
      assert(dst == 0);
      toHost.push_back(std::vector<Byte>(p, p+n));
   }
} sink;
Dmg07Transport peer(sink);

void RETRO_CALLCONV poll() {
   ++polls;
   if (stopOnPoll) { device->stop(); return; }
   if (dropPackets) return;
   while (!toClient.empty()) {
      std::vector<Byte> msg = toClient.front(); toClient.pop_front();
      assert(peer.receive(0,&msg[0], msg.size()));
   }
   Byte in = 0;
   while (peer.canExchange()) {
      Byte out = remoteRounds % 4 < 2 ? 0x88 : 0;
      assert(peer.exchange(out, true, in) == Dmg07Transport::Clocked);
      ++remoteRounds;
   }
   while (!toHost.empty() && device->started()) {
      std::vector<Byte> msg = toHost.front(); toHost.pop_front();
      assert(device->receive(&msg[0], msg.size(), 51));
   }
}
void reset(Dmg07Netpacket &d) {
   d.stop(); peer.stop();
   device = &d;
   elapsed = polls = sends = sleeps = remoteRounds = 0;
   stopOnSend = stopOnPoll = dropPackets = false;
   expectedOptimized = true;
   toHost.clear(); toClient.clear();
}
void startHostWithPeer(Dmg07Netpacket &d, bool optimized = true) {
   expectedOptimized = optimized;
   d.start(0, sendFn, poll, optimized);
   assert(d.connected(51));
   peer.startClient();
   d.beforeRun();
   Byte in = 0;
   const Byte initial[] = {0x88,0x88,0x28,4};
   for (unsigned i = 0; i < 4; ++i)
      assert(d.externalClockExchange(i, false, initial[i], true, in));
   assert(d.hostPorts() == 3 && !d.failed());
   assert(d.externalClockPeriod() > 0);
}

void timeoutAndRecovery(bool optimized) {
   Dmg07Netpacket d(now, sleep);
   reset(d);
   startHostWithPeer(d, optimized);
   dropPackets = true;
   Byte in = 0xEE;
   assert(d.externalClockExchange(4, false, 0x88, true, in));
   assert(in == 0xFE);
   in = 0xE7;
   assert(!d.externalClockExchange(5, false, 0x88, true, in));
   assert(in == 0xE7 && elapsed >= 3000 && elapsed <= 3010);
   assert(d.failed() && d.externalClockPeriod() == 0);
   assert(d.takeFailure() == Dmg07Netpacket::ReplyTimeout);
   assert(d.takeFailure() == Dmg07Netpacket::None);
   d.stop();
   reset(d);
   startHostWithPeer(d);
   assert(!d.failed());
   // No sending or polling from reset/load callback.
   unsigned const before = sends, oldPolls = polls;
   d.externalClockReset();
   assert(d.externalClockPeriod() == 0 && sends == before && polls == oldPolls);
   d.beforeRun();
   assert(d.failed() && sends > before);
   assert(d.takeFailure() == Dmg07Netpacket::StateDiscontinuity);
}
void remoteAbort() {
   Dmg07Netpacket d(now, sleep);
   reset(d);
   startHostWithPeer(d);
   d.beforeRun();
   peer.abort();
   // Deliver the Abort through the receive callback. The peer has stopped
   // consuming plans, so do not run the regular simulated-peer poll.
   assert(toHost.size() == 1);
   std::vector<Byte> const &packet = toHost.front();
   assert(d.receive(&packet[0], packet.size(), 51));
   assert(d.failed() && d.externalClockPeriod() == 0);
   assert(d.takeFailure() == Dmg07Netpacket::RemoteAbort);
   assert(d.takeFailure() == Dmg07Netpacket::None);
}
void clockTimeout() {
   Dmg07Netpacket d(now, sleep);
   reset(d);
   startHostWithPeer(d);
   Byte in = 0;
   // Move the ACK pair to positions 2/3, hence the four start bytes to
   // positions 2/3/0/1. This is a fallback alignment: unlike the common
   // position-1 start, the fourth byte has no fixed following period.
   const Byte ping[] = {0,0,0x88,0x88,0x28,4,0xAA,0xAA,0xAA};
   for (unsigned i = 0; i < sizeof ping; ++i)
      assert(d.externalClockExchange(i, false, ping[i], true, in));
   // The fourth AA is at position 1. Its following period depends on
   // whether the host can commit this byte and enter Sync.
   // First ensure the preceding single's reply has been received so this
   // byte can clock; the following one cannot be committed until poll.
   d.beforeRun();
   dropPackets = true;
   assert(d.externalClockExchange(sizeof ping, false, 0xAA, true, in));
   assert(d.failed() && d.externalClockPeriod() == 0);
   assert(d.takeFailure() == Dmg07Netpacket::ClockTimeout);
}
void detachInCallback() {
   Dmg07Netpacket d(now, sleep);
   reset(d);
   startHostWithPeer(d);
   Byte in = 0;
   assert(d.externalClockExchange(0, false, 0x88, true, in));
   stopOnPoll = true;
   in = 0xE7;
   assert(!d.externalClockExchange(0, false, 0x88, true, in));
   assert(in == 0xE7 && !d.started() && !d.externalClockPeriod());
   reset(d);
   stopOnSend = true;
   d.start(51, sendFn, poll);
   assert(d.started() && !sends);
   d.beforeRun(); // stop while flushing the first client Hello
   assert(!d.started() && !d.externalClockPeriod() && sends == 1);
}
// Host of a real client wrapper, with delivery controlled by the test.
struct HostSink : Dmg07PacketSink {
   std::deque<std::vector<Byte> > outgoing;
   void send(uint16_t dst, const Byte *p, size_t n) {
      assert(dst == 51);
      outgoing.push_back(std::vector<Byte>(p,p+n));
   }
};

void deferredHelloAndRetry() {
   Dmg07Netpacket d(now, sleep);
   reset(d);
   HostSink hostSink;
   Dmg07Transport host(hostSink);
   host.startHost();
   d.start(51, sendFn, poll);
   assert(d.started() && !sends && !d.helloAttempts());
   // Incoming unrelated data during startup must not flush Hello.
   Byte invalid[12] = {};
   assert(!d.receive(invalid, sizeof invalid, 0) && !sends);
   elapsed = 6000; // frontend has not yet started running emulated frames
   dropPackets = true; // do not deliver anything from the fake polling bus
   d.beforeRun();
   assert(!d.failed() && sends == 1 && d.helloAttempts() == 1);
   std::vector<Byte> hello = toClient.front();
   toClient.pop_front();
   assert(hello.size() == 12 && hello[3] == Dmg07Transport::Hello);
   assert(!host.receive(51,&hello[0],hello.size())); // host hasn't reserved it yet
   assert(host.connect(51));
   elapsed = 6249;
   d.beforeRun();
   assert(sends == 1);
   elapsed = 6250;
   d.beforeRun();
   assert(sends == 2 && d.helloAttempts() == 2 && toClient.size() == 1);
   hello = toClient.front(); toClient.pop_front();
   assert(host.receive(51,&hello[0],hello.size()));
   assert(host.receive(51,&hello[0],hello.size())); // retry while pending
   assert(host.hostPorts() == 1);
   Byte in = 0;
   const Byte initial[] = {0x88,0x88,0x28,4};
   for (unsigned i = 0; i < 4; ++i)
      assert(host.exchange(initial[i],true,in) == Dmg07Transport::Clocked);
   assert(host.hostPorts() == 3 && hostSink.outgoing.size() == 2);
   assert(hostSink.outgoing.front()[3] == Dmg07Transport::Welcome);
   const uint32_t next = host.hostNextSequence();
   assert(host.receive(51,&hello[0],hello.size())); // retry already admitted
   assert(host.hostNextSequence() == next && hostSink.outgoing.size() == 2);
   while (!hostSink.outgoing.empty()) {
      std::vector<Byte> msg = hostSink.outgoing.front();
      hostSink.outgoing.pop_front();
      assert(d.receive(&msg[0],msg.size(),0));
   }
   assert(d.portIndex() == 1 && d.externalClockPeriod() > 0);
   elapsed = 12000;
   d.beforeRun();
   assert(!d.failed() && sends == 2 && d.helloAttempts() == 2);
   assert(d.externalClockExchange(0,false,0x88,true,in) && in == 0xFE);
   assert(sends == 3 && toClient.front()[3] == Dmg07Transport::Reply);
   std::vector<Byte> reply = toClient.front(); toClient.pop_front();
   assert(host.receive(51,&reply[0],reply.size()));
   assert(host.exchange(0x88,true,in) == Dmg07Transport::Clocked);
   assert(host.hostPorts() == 3 && host.hostNextSequence() == next+1);
}
void noFrontendPollingAndAdmissionTimeout() {
   Dmg07Netpacket d(now, sleep);
   reset(d);
   // No Welcome. Until the admission deadline there is no clock.
   d.start(51, sendFn, 0);
   assert(d.portIndex() == -1 && !d.externalClockPeriod());
   d.beforeRun();
   elapsed = 4999; d.beforeRun(); assert(!d.failed());
   elapsed = 5000; d.beforeRun(); assert(d.failed());
   assert(d.takeFailure() == Dmg07Netpacket::AdmissionTimeout);
   reset(d);
   d.start(0, sendFn, 0);
   assert(d.connected(51));
   peer.startClient();
   assert(d.receive(&toHost.front()[0], toHost.front().size(), 51));
   toHost.pop_front();
   Byte in = 0;
   const Byte initial[] = {0x88,0x88,0x28,4};
   for (unsigned i = 0; i < 4; ++i) assert(d.externalClockExchange(i, false, initial[i], true, in));
   assert(d.externalClockExchange(4, false, 0x88, true, in));
   in = 0xE7;
   assert(!d.externalClockExchange(5, false, 0x88, true, in));
   assert(in == 0xE7 && d.takeFailure() == Dmg07Netpacket::NoPolling);
}
}

int main() {
   timeoutAndRecovery(false);
   timeoutAndRecovery(true);
   puts("PASS: standard and optimized room waits use the selected policy");
   puts("PASS: missing reply timeout, restart, deferred reset abort");
   remoteAbort();
   puts("PASS: a peer abort is reported as remote, not as a local protocol error");
   clockTimeout();
   puts("PASS: unknown next virtual period times out at the same clock boundary");
   detachInCallback();
   puts("PASS: frontend stop during poll or send");
   deferredHelloAndRetry();
   puts("PASS: deferred first Hello, lost early request, retry and idempotent admission");
   noFrontendPollingAndAdmissionTimeout();
   puts("PASS: admission timeout and unavailable polling");
   puts("DMG-07 netpacket adapter: all tests passed");
}
