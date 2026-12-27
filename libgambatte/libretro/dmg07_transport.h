#ifndef GAMBATTE_DMG07_TRANSPORT_H
#define GAMBATTE_DMG07_TRANSPORT_H

/* Host-authoritative DMG-07 transport, independent of the frontend.
 * Distributed under the GNU GPL version 2 (see COPYING).
 *
 * The host owns the hardware model and the four fixed physical slots.
 * Discovery and synchronization use single-byte plans because their next
 * output may depend on the response. In the transmission phase a complete
 * group returns the PREVIOUS group's buffered bytes. Announce that group
 * once, receive each client's compact prefix (SIZE + 1 rounds at most) once,
 * and commit the hub after the host has clocked the whole group. Only the
 * local master must retain its remaining outgoing bytes (restart requests).
 *
 * All packets are reliable and sequenced per sender/recipient. The sink
 * copies/enqueues bytes before returning; it must not re-enter this object.
 * The transport itself never sleeps, reads a socket, or calls the frontend.
 * A caller may poll its network while exchange() returns Waiting, but must
 * retry with the SAME sampled SB/SC and must bound that wait. No missing
 * reply is fabricated. A disconnect is explicitly communicated to the hub.
 * Delays are virtual DMG cycles; never subtract clocks from different PCs.
 */

#include "dmg07_hub.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace gambatte {

class Dmg07PacketSink {
public:
   virtual ~Dmg07PacketSink() {}
   virtual void send(uint16_t recipient, const uint8_t *bytes, size_t length) = 0;
};

class Dmg07Transport {
public:
   typedef Dmg07Hub::Byte Byte;
   typedef Dmg07Hub::Ports Ports;
   enum Role { Idle, Host, Client };
   enum Step { NoClock, Waiting, Clocked };
   enum Failure { NoFailure, LocalAbort, PeerAbort };
   enum WireKind { Hello = 1, Welcome, Single, Group, Reply, Abort };

   // Optional observation of a committed discovery/sync round. No mutation
   // of the hub and no network calls are permitted from the observer.
   struct DiscoveryRound {
      uint32_t sequence, period;
      Dmg07Hub::Phase phase, phaseAfter;
      unsigned position, rate, size;
      Ports ports, armed, readyBefore, readyAfter;
      Byte toGb[4], fromGb[4];
   };
   typedef void (*DiscoveryTrace)(DiscoveryRound const &);
   void setDiscoveryTrace(DiscoveryTrace trace) { trace_ = trace; }

   // Observe the actual local SB/SC sample of every consumed clock round,
   // including data bytes outside the compact reply. Each port writes its
   // own trace, so recording never changes the packets or their cadence.
   struct WireRound {
      uint32_t sequence, period;
      unsigned offset, count, collect, port;
      int hostPhase; // -1 on clients; match sequence/offset to host
      Byte kind, toGb, fromGb;
      bool armed;
   };
   typedef void (*WireTrace)(WireRound const &);
   void setWireTrace(WireTrace trace) { wireTrace_ = trace; }

   explicit Dmg07Transport(Dmg07PacketSink &sink)
      : sink_(sink), tokenCounter_(0), trace_(0), wireTrace_(0) { stop(); }

   // Session lifecycle is called by the transport owner, never implicitly by
   // the emulated CPU. Only the host accepts connection callbacks.
   void startHost() {
      stop();
      role_ = Host;
      hub_.setPorts(1);
      prepareHost();
   }

   void startClient(bool sendHello = true) {
      stop();
      role_ = Client;
      if (sendHello)
         requestAdmission();
   }

   // Retrying Hello is safe until Welcome assigns a slot. Some frontends
   // call start before their packet path is able to route a client packet.
   bool requestAdmission() {
      if (role_ != Client || failed() || clientSlot_ >= 0)
         return false;
      Byte p[Header];
      header(p, Hello, 0, 0);
      sink_.send(0, p, sizeof p);
      return true;
   }

   void stop() {
      role_ = Idle;
      failure_ = NoFailure;
      hub_.setPorts(0);
      hub_.reset();
      for (unsigned i = 0; i < 3; ++i)
         peers_[i].clear();
      hostSequence_ = clientExpected_ = clientToken_ = clientHint_ = consumedHint_ = 0;
      hostOffset_ = clientOffset_ = 0;
      expected_ = answered_ = 0;
      clientSlot_ = -1;
      queueHead_ = queueCount_ = 0;
      hostPlan_.count = 0;
      hostPlan_.after = 0;
   }

   // Called on timeout / state discontinuity, NOT on an ordinary disconnection
   // reported by the frontend. Abort the adapter session rather than inject
   // incorrect serial bytes or let the machines silently diverge.
   void abort() { abortSession(LocalAbort); }

   Role role() const { return role_; }
   bool failed() const { return failure_ != NoFailure; }
   Failure failure() const { return failure_; }
   int portIndex() const { return role_ == Host ? 0 : clientSlot_; }
   Dmg07Hub::Phase hostPhase() const { return hub_.phase(); }
   Ports hostPorts() const { return hub_.ports(); }
   Ports hostReadyPorts() const { return hub_.readyPorts(); }
   Ports hostSessionPorts() const { return hub_.sessionPorts(); }
   uint32_t hostNextSequence() const { return hostSequence_; }

   // Reserve one physical slot per RetroArch client ID (IDs do not have to
   // be consecutive). A peer becomes visible to the hardware at a subsequent
   // FE/discovery boundary, once it has sent Hello. No renumbering on leave.
   bool connect(uint16_t id) {
      if (role_ != Host || failed() || id == 0 || id == 0xFFFF || !hub_.canJoin()
            || findPeer(id) >= 0)
         return false;
      for (unsigned i = 0; i < 3; ++i) {
         if (!peers_[i].token) {
            Peer &peer = peers_[i];
            peer.clear();
            peer.id = id;
            if (++tokenCounter_ == 0)
               ++tokenCounter_;
            peer.token = tokenCounter_;
            return true;
         }
      }
      return false;
   }

   void disconnect(uint16_t id) {
      if (role_ == Client && id == 0) {
         stop();
         return;
      }
      if (role_ != Host || failed())
         return;
      int const slot = findPeer(id);
      if (slot < 0)
         return;
      Ports const bit = portBit(static_cast<unsigned>(slot) + 1);
      peers_[slot].clear();
      expected_ &= static_cast<Ports>(~bit);
      answered_ &= static_cast<Ports>(~bit);
      hub_.setPorts(activePorts());
      finishHost(); // an explicitly gone port is not a missing reply
   }

   // Next delay in normal-speed cycles, measured from the preceding virtual
   // clock round. It remains meaningful while a needed packet is in flight.
   // Zero before the first plan (join), after abort/stop, or at an uncertain
   // ping-to-sync boundary. In the last case, the owner must poll at the
   // current boundary until the next period is known (not advance GB time).
   uint32_t nextDelay() const {
      if (failed() || role_ == Idle)
         return 0;
      if (role_ == Host) {
         if (hostOffset_ == hostPlan_.count)
            return hostPlan_.after;
         return hostOffset_ ? hostPlan_.spacing : hostPlan_.first;
      }
      if (!queueCount_)
         return consumedHint_;
      Plan const &plan = queue_[queueHead_];
      return clientOffset_ ? plan.spacing : plan.first;
   }

   // True only when this machine has been admitted to a clock stream but must
   // obtain its next period before emulation can continue. Distinguishes an
   // unassigned client (dormant) from a rare dynamic ping transition.
   bool waitingForPeriod() const {
      return !failed() && role_ != Idle && nextDelay() == 0
         && (role_ == Host || clientSlot_ >= 0);
   }

   // Pure readiness query for the polling wrapper. True does not advance
   // the virtual clock or sample the guest's serial registers.
   bool canExchange() const {
      return !failed() && (role_ == Host ? hostOffset_ < hostPlan_.count
                                      : role_ == Client && queueCount_ != 0);
   }

   // Process one due virtual byte. Clocked consumes the round even when the
   // guest was unarmed; the caller delivers "in" to the guest only if armed.
   // Waiting never consumes that round or modifies the supplied input byte.
   Step exchange(Byte out, bool armed, Byte &in) {
      if (failed() || role_ == Idle)
         return NoClock;
      if (role_ == Host) {
         if (hostOffset_ == hostPlan_.count) {
            finishHost();
            if (failed())
               return NoClock;
            if (hostOffset_ == hostPlan_.count)
               return Waiting;
         }
         in = hostPlan_.data[hostOffset_];
         observeWire(hostPlan_, hostOffset_, out, armed, in);
         localData_[hostOffset_] = out;
         localArmed_[hostOffset_] = armed ? 1 : 0;
         ++hostOffset_;
         finishHost();
         return Clocked;
      }
      if (!queueCount_)
         return Waiting;
      Plan const &plan = queue_[queueHead_];
      in = plan.data[clientOffset_];
      observeWire(plan, clientOffset_, out, armed, in);
      if (clientOffset_ < plan.collect) {
         clientData_[clientOffset_] = out;
         clientArmed_[clientOffset_] = armed ? 1 : 0;
      }
      ++clientOffset_;
      if (clientOffset_ == plan.collect)
         sendReply(plan);
      if (clientOffset_ == plan.count) {
         consumedHint_ = plan.after;
         queueHead_ = (queueHead_ + 1) % QueueSize;
         --queueCount_;
         clientOffset_ = 0;
      }
      return Clocked;
   }

   // Wire decoding validates type, exact length, bounded counts, source,
   // per-connection token and sequence before changing protocol state. A
   // malformed/stale/duplicate packet is ignored (and reported to caller).
   bool receive(uint16_t sender, const void *buf, size_t length) {
      if (role_ == Idle || failed() || !buf || length < Header)
         return false;
      Byte const *p = static_cast<Byte const *>(buf);
      if (p[0] != 'D' || p[1] != '7' || p[2] != 1)
         return false;
      Byte const kind = p[3];
      uint32_t const token = get32(p + 4), seq = get32(p + 8);
      if (role_ == Host) {
         int const slot = findPeer(sender);
         if (slot < 0)
            return false;
         Peer &peer = peers_[slot];
         if (kind == Hello) {
            if (length != Header || token || seq)
               return false;
            // Idempotent: a retry from an already reserved/admitted peer
            // never assigns it another slot or resets its plan sequence.
            peer.hello = true;
            return true;
         }
         if (!peer.active || token != peer.token)
            return false;
         if (kind == Abort && length == Header) {
            abortSession(PeerAbort);
            return true;
         }
         Ports const bit = portBit(static_cast<unsigned>(slot) + 1);
         if (kind != Reply || seq != hostPlan_.sequence || !(expected_ & bit)
               || (answered_ & bit) || length < ReplyHeader)
            return false;
         unsigned const count = get16(p + Header);
         if (count != hostPlan_.collect || length != ReplyHeader + 2 * count)
            return false;
         for (unsigned i = 0; i < count; ++i)
            if (p[ReplyHeader + 2 * i] > 1)
               return false;
         for (unsigned i = 0; i < count; ++i) {
            peer.armed[i] = p[ReplyHeader + 2 * i];
            peer.data[i] = p[ReplyHeader + 2 * i + 1];
         }
         answered_ |= bit;
         finishHost();
         return true;
      }

      if (sender != 0)
         return false;
      if (kind == Welcome) {
         if (length != Header + 1 || clientSlot_ >= 0 || !token
               || p[Header] < 1 || p[Header] > 3)
            return false;
         clientSlot_ = p[Header];
         clientToken_ = token;
         clientExpected_ = seq;
         return true;
      }
      if (clientSlot_ < 0 || token != clientToken_)
         return false;
      if (kind == Abort && length == Header) {
         failure_ = PeerAbort;
         return true;
      }
      if ((kind != Single && kind != Group) || seq != clientExpected_
            || queueCount_ == QueueSize || length < PlanHeader)
         return false;
      unsigned const count = get16(p + Header), collect = get16(p + Header + 2);
      uint32_t const first = get32(p + Header + 4), spacing = get32(p + Header + 8),
                     after = get32(p + Header + 12);
      if (!count || count > Dmg07Hub::MaxGroupSize || !collect
            || collect > Dmg07Hub::MaxReplySamples || collect > count
            || length != PlanHeader + count || !validPeriod(first)
            || !validPeriod(spacing) || (after && !validPeriod(after))
            || (clientHint_ && first != clientHint_))
         return false;
      if (kind == Single && (count != 1 || collect != 1))
         return false;
      if (kind == Group && (count > 4 * collect || !after))
         return false;
      Plan &plan = queue_[(queueHead_ + queueCount_) % QueueSize];
      plan.sequence = seq;
      plan.kind = kind;
      plan.count = count;
      plan.collect = collect;
      plan.first = first;
      plan.spacing = spacing;
      plan.after = after;
      memcpy(plan.data, p + PlanHeader, count);
      ++queueCount_;
      ++clientExpected_;
      clientHint_ = after;
      return true;
   }

private:
   void abortSession(Failure reason) {
      if (role_ == Idle || failed())
         return;
      failure_ = reason;
      if (role_ == Host) {
         for (unsigned i = 0; i < 3; ++i)
            if (peers_[i].active)
               sendAbort(peers_[i].id, peers_[i].token, hostPlan_.sequence);
      } else if (clientSlot_ >= 0) {
         sendAbort(0, clientToken_, clientExpected_);
      }
   }

   enum { Header = 12, PlanHeader = 28, ReplyHeader = 14, QueueSize = 2 };
   struct Plan {
      uint32_t sequence, first, spacing, after;
      unsigned count, collect;
      Byte kind;
      Byte data[Dmg07Hub::MaxGroupSize];
   };
   struct Peer {
      uint16_t id;
      uint32_t token;
      bool hello, active;
      Byte data[Dmg07Hub::MaxReplySamples], armed[Dmg07Hub::MaxReplySamples];
      void clear() { id = 0; token = 0; hello = active = false; }
   };

   void observeWire(Plan const &plan, unsigned offset, Byte out, bool armed, Byte in) {
      if (!wireTrace_) return;
      WireRound r;
      r.sequence = plan.sequence;
      r.period = offset ? plan.spacing : plan.first;
      r.offset = offset;
      r.count = plan.count;
      r.collect = plan.collect;
      r.port = static_cast<unsigned>(portIndex()) + 1;
      r.hostPhase = role_ == Host ? static_cast<int>(hub_.phase()) : -1;
      r.kind = plan.kind;
      r.toGb = in;
      r.fromGb = out;
      r.armed = armed;
      wireTrace_(r);
   }

   static Ports portBit(unsigned port) { return static_cast<Ports>(1u << port); }
   static bool validPeriod(uint32_t p) { return p && p <= 0x1FFFFFFFu; }
   static unsigned get16(const Byte *p) { return p[0] | (static_cast<unsigned>(p[1]) << 8); }
   static uint32_t get32(const Byte *p) {
      return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8)
         | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
   }
   static void put16(Byte *p, unsigned v) { p[0] = static_cast<Byte>(v); p[1] = static_cast<Byte>(v >> 8); }
   static void put32(Byte *p, uint32_t v) {
      for (unsigned i = 0; i < 4; ++i)
         p[i] = static_cast<Byte>(v >> (8 * i));
   }
   static void header(Byte *p, Byte kind, uint32_t token, uint32_t seq) {
      p[0] = 'D'; p[1] = '7'; p[2] = 1; p[3] = kind;
      put32(p + 4, token); put32(p + 8, seq);
   }

   int findPeer(uint16_t id) const {
      for (unsigned i = 0; i < 3; ++i)
         if (peers_[i].token && peers_[i].id == id)
            return static_cast<int>(i);
      return -1;
   }
   Ports activePorts() const {
      Ports mask = 1;
      for (unsigned i = 0; i < 3; ++i)
         if (peers_[i].active)
            mask |= portBit(i + 1);
      return mask;
   }
   void sendAbort(uint16_t id, uint32_t token, uint32_t sequence) {
      Byte p[Header]; header(p, Abort, token, sequence);
      sink_.send(id, p, sizeof p);
   }
   void sendWelcome(unsigned i) {
      Peer const &peer = peers_[i];
      Byte p[Header + 1]; header(p, Welcome, peer.token, hostSequence_);
      p[Header] = static_cast<Byte>(i + 1);
      sink_.send(peer.id, p, sizeof p);
   }
   void sendPlan(Peer const &peer, Plan const &plan, Byte singleValue) {
      Byte p[PlanHeader + Dmg07Hub::MaxGroupSize];
      header(p, plan.kind, peer.token, plan.sequence);
      put16(p + Header, plan.count); put16(p + Header + 2, plan.collect);
      put32(p + Header + 4, plan.first); put32(p + Header + 8, plan.spacing);
      put32(p + Header + 12, plan.after);
      if (plan.kind == Single)
         p[PlanHeader] = singleValue; // port-specific ping status/ID
      else
         memcpy(p + PlanHeader, plan.data, plan.count);
      sink_.send(peer.id, p, PlanHeader + plan.count);
   }
   void sendReply(Plan const &plan) {
      Byte p[ReplyHeader + 2 * Dmg07Hub::MaxReplySamples];
      header(p, Reply, clientToken_, plan.sequence);
      put16(p + Header, plan.collect);
      for (unsigned i = 0; i < plan.collect; ++i) {
         p[ReplyHeader + 2 * i] = clientArmed_[i];
         p[ReplyHeader + 2 * i + 1] = clientData_[i];
      }
      sink_.send(0, p, ReplyHeader + 2 * plan.collect);
   }

   void prepareHost() {
      // Admit pending peers at a fresh ping, never halfway through a group.
      if (hub_.atPingBoundary()) {
         for (unsigned i = 0; i < 3; ++i) {
            Peer &peer = peers_[i];
            if (peer.token && peer.hello && !peer.active) {
               peer.active = true;
               sendWelcome(i);
            }
         }
         hub_.setPorts(activePorts());
      }
      hostPlan_.sequence = hostSequence_++;
      hostPlan_.first = hub_.nextDelayCycles();
      Byte single[4] = {0, 0, 0, 0};
      if (hub_.phase() == Dmg07Hub::Data) {
         hostPlan_.kind = Group;
         hostPlan_.count = hub_.previewDataGroup(hostPlan_.data,
               hostPlan_.collect, hostPlan_.spacing, hostPlan_.after);
         if (!hostPlan_.count) { abort(); return; }
      } else {
         hub_.output(single);
         memcpy(hostSingle_, single, sizeof hostSingle_);
         hostPlan_.kind = Single;
         hostPlan_.count = hostPlan_.collect = 1;
         hostPlan_.spacing = hostPlan_.first; // unused for one byte
         hostPlan_.after = hub_.singleAfterHint();
         hostPlan_.data[0] = single[0];
      }
      hostOffset_ = 0;
      expected_ = activePorts() & 0x0E;
      answered_ = 0;
      for (unsigned i = 0; i < 3; ++i)
         if (peers_[i].active)
            sendPlan(peers_[i], hostPlan_, single[i + 1]);
   }

   void finishHost() {
      if (failed() || hostOffset_ != hostPlan_.count || (answered_ & expected_) != expected_)
         return;
      // All externally visible bytes have already been announced. Replay
      // the sampled master SB/SC values and the compact client contributions
      // through the existing hardware model to prepare the next group.
      for (unsigned pos = 0; pos < hostPlan_.count; ++pos) {
         Byte from[4] = {localData_[pos], 0, 0, 0};
         Ports armed = localArmed_[pos] ? 1 : 0;
         if (pos < hostPlan_.collect) {
            for (unsigned i = 0; i < 3; ++i) {
               Ports const bit = portBit(i + 1);
               if (expected_ & bit) {
                  // Preserve the actual sampled SB even when SC was
                  // unarmed. The hub still ignores it using the armed mask.
                  from[i + 1] = peers_[i].data[pos];
                  if (peers_[i].armed[pos])
                     armed |= bit;
               }
            }
         }
         if (trace_ && hostPlan_.kind == Single) {
            DiscoveryRound r;
            r.sequence = hostPlan_.sequence;
            r.period = hostPlan_.first;
            r.phase = hub_.phase();
            r.position = hub_.phasePosition();
            r.ports = hub_.ports();
            r.armed = armed;
            r.readyBefore = hub_.readyPorts();
            memcpy(r.toGb, hostSingle_, sizeof r.toGb);
            memcpy(r.fromGb, from, sizeof r.fromGb);
            hub_.advance(from, armed);
            r.phaseAfter = hub_.phase();
            r.readyAfter = hub_.readyPorts();
            r.rate = hub_.rate();
            r.size = hub_.packetSize();
            trace_(r);
         } else {
            hub_.advance(from, armed);
         }
      }
      if (hostPlan_.after && hostPlan_.after != hub_.nextDelayCycles()) {
         abort(); // violated a promised timing, cannot safely continue
         return;
      }
      prepareHost();
   }

   Dmg07PacketSink &sink_;
   uint32_t tokenCounter_;
   DiscoveryTrace trace_;
   WireTrace wireTrace_;
   Role role_;
   Failure failure_;
   Dmg07Hub hub_;
   Peer peers_[3];
   Plan hostPlan_, queue_[QueueSize];
   Byte hostSingle_[4];
   unsigned hostOffset_, clientOffset_, queueHead_, queueCount_;
   Ports expected_, answered_;
   uint32_t hostSequence_, clientExpected_, clientToken_, clientHint_, consumedHint_;
   int clientSlot_;
   Byte localData_[Dmg07Hub::MaxGroupSize], localArmed_[Dmg07Hub::MaxGroupSize];
   Byte clientData_[Dmg07Hub::MaxReplySamples], clientArmed_[Dmg07Hub::MaxReplySamples];

   Dmg07Transport(Dmg07Transport const &);
   Dmg07Transport &operator=(Dmg07Transport const &);
};

} // namespace gambatte

#endif
