#ifndef GAMBATTE_DMG07_NETPACKET_H
#define GAMBATTE_DMG07_NETPACKET_H

/* Libretro-facing clock and transport adapter for the DMG-07 hub.
 * Distributed under the GNU GPL version 2 (see COPYING).
 * Only the netpacket callbacks or retro_run may send/poll packets.
 * The CPU samples SB/SC once at a due edge; never run it ahead or
 * fabricate a byte just because packets have not arrived yet.
 */

#include <libretro.h>
#include "serial_io.h"
#include "dmg07_transport.h"
#include "hb_netpacket_wait.h"
#include <deque>
#include <vector>

#define DMG07_NP_PROTOCOL "gambatte-dmg07-1"

namespace gambatte {

class Dmg07Netpacket : public SerialIO, private Dmg07PacketSink {
public:
   // Injectable clock/sleep for deterministic timeout tests, no dependency
   // on a particular scheduling resolution in the frontend.
   typedef unsigned long (*NowFn)();
   typedef void (*SleepFn)(long, bool);
   enum Failure { None, AdmissionTimeout, ReplyTimeout, ClockTimeout,
                  StateDiscontinuity, RemoteAbort, NoPolling, ProtocolError };
   explicit Dmg07Netpacket(NowFn now = hb_netpacket_wait::now_ms,
                           SleepFn sleep = 0)
      : transport_(*this), now_(now), sleep_(sleep), optimizedWaits_(true), send_(0), poll_(0),
        flushing_(false), resetPending_(false), failure_(None),
        failureReported_(false), admissionStarted_(0), lastHello_(0),
        helloAttempts_(0), epoch_(0) {}

   void start(uint16_t client, retro_netpacket_send_t sendFn,
              retro_netpacket_poll_receive_t pollFn, bool optimizedWaits = true) {
      stop();
      optimizedWaits_ = optimizedWaits;
      if (!sendFn) return;
      send_ = sendFn;
      poll_ = pollFn;
      if (client == 0) transport_.startHost();
      else transport_.startClient(false);
      // The frontend may call start() before its local player is fully
      // marked as connected. Do not even queue Hello until retro_run;
      // another callback could otherwise flush the queue too early.
   }
   void stop() {
      ++epoch_;
      send_ = 0;
      poll_ = 0;
      transport_.stop();
      outgoing_.clear();
      resetPending_ = false;
      failure_ = None;
      failureReported_ = false;
      admissionStarted_ = lastHello_ = 0;
      helloAttempts_ = 0;
   }
   bool started() const { return send_ != 0; }
   bool failed() const { return failure_ != None || transport_.failed(); }
   int portIndex() const { return transport_.portIndex(); }
   Dmg07Hub::Ports hostPorts() const { return transport_.hostPorts(); }
   Dmg07Hub::Phase hostPhase() const { return transport_.hostPhase(); }
   Dmg07Hub::Ports hostSessionPorts() const { return transport_.hostSessionPorts(); }
   uint32_t hostNextSequence() const { return transport_.hostNextSequence(); }
   unsigned helloAttempts() const { return helloAttempts_; }
   void setDiscoveryTrace(Dmg07Transport::DiscoveryTrace trace) {
      transport_.setDiscoveryTrace(trace);
   }
   void setWireTrace(Dmg07Transport::WireTrace trace) {
      transport_.setWireTrace(trace);
   }

   bool connected(uint16_t id) {
      return started() && !failed() && !resetPending_ && transport_.connect(id);
   }
   void disconnected(uint16_t id) {
      if (!started()) return;
      transport_.disconnect(id);
      // A frontend normally reports host loss via stop(), but do not
      // retain a clock if a client receives a host-disconnected callback.
      if (transport_.role() == Dmg07Transport::Idle) { stop(); return; }
      noteTransportFailure();
      flush();
   }
   bool receive(const void *p, size_t n, uint16_t sender) {
      if (!started() || failed() || resetPending_) return false;
      bool const ok = transport_.receive(sender, p, n);
      noteTransportFailure();
      flush();
      return ok;
   }

   // Invoked before the CPU begins a frontend frame. Ordinary packets can
   // also arrive at frontend frame boundaries, without an explicit poll.
   void beforeRun() {
      if (!started()) return;
      if (resetPending_) {
         resetPending_ = false;
         fail(StateDiscontinuity);
         return;
      }
      if (failed()) return;
      unsigned const epoch = epoch_;
      if (awaitingAdmission() && !helloAttempts_ && transport_.requestAdmission()) {
         admissionStarted_ = lastHello_ = now_();
         ++helloAttempts_;
         flush();
      }
      if (!sameSession(epoch) || failed()) return;
      pollOnce();
      if (!sameSession(epoch) || failed()) return;
      if (awaitingAdmission()) {
         unsigned long const now = now_();
         if (now - admissionStarted_ >= AdmissionWaitMs) {
            fail(AdmissionTimeout);
         } else if (now - lastHello_ >= HelloRetryMs && transport_.requestAdmission()) {
            lastHello_ = now;
            ++helloAttempts_;
            flush();
         }
         return; // still running an unconnected GB until the first FE plan
      }
      // Welcome and the first plan may arrive in different callbacks. In
      // particular, don't start advancing virtual time with a missing period.
      waitForPeriod(epoch);
   }

   Failure takeFailure() {
      if (failureReported_ || failure_ == None) return None;
      failureReported_ = true;
      return failure_;
   }

   virtual bool hasExternalClock() const { return true; }
   virtual unsigned long externalClockPeriod() const {
      return started() && !resetPending_ && !failed() ? transport_.nextDelay() : 0;
   }
   virtual bool check(unsigned char, unsigned char &, bool &) { return false; }
   virtual unsigned char send(unsigned char, bool) { return 0xFF; }
   virtual void externalClockReset() {
      // Called during reset/load, outside the permitted netpacket context.
      // Abort on the following retro_run, not during the state operation.
      if (started()) resetPending_ = true;
   }

   virtual bool externalClockExchange(unsigned long, bool,
                                      unsigned char out, bool armed, unsigned char &in) {
      if (!started() || resetPending_ || failed()) return false;
      unsigned const epoch = epoch_;
      unsigned long const began = now_();
      Dmg07Transport::Step result;
      do {
         result = transport_.exchange(out, armed, in);
         noteTransportFailure();
         flush();
         if (!sameSession(epoch)) return false;
         if (result != Dmg07Transport::Waiting) break;
         if (!pollUntil(began, ReplyTimeout, epoch)) return false;
      } while (!failed() && !resetPending_);
      if (result != Dmg07Transport::Clocked) return false;

      // If the just-completed byte can change the next period, wait here
      // at this virtual boundary. The Memory layer otherwise treats a zero
      // period as dormant and anchors a future period to a later CPU cycle.
      // A successfully clocked byte remains valid even if the following
      // group fails; never deliver it after an actual detach/session change.
      waitForPeriod(epoch);
      return sameSession(epoch) && !resetPending_;
   }

private:
   enum { WaitMs = 3000, AdmissionWaitMs = 5000, HelloRetryMs = 250, SleepUs = 200 };
   struct Packet {
      uint16_t dst;
      std::vector<uint8_t> bytes;
   };
   virtual void send(uint16_t dst, const uint8_t *p, size_t n) {
      Packet packet;
      packet.dst = dst;
      packet.bytes.assign(p, p + n);
      outgoing_.push_back(packet);
   }
   // The pure transport never re-enters itself through its sink, even
   // if a frontend send invokes a stop/disconnect callback synchronously.
   void flush() {
      if (flushing_) return;
      flushing_ = true;
      while (started() && !outgoing_.empty()) {
         Packet packet = outgoing_.front();
         outgoing_.pop_front();
         send_(RETRO_NETPACKET_RELIABLE | RETRO_NETPACKET_FLUSH_HINT,
               &packet.bytes[0], packet.bytes.size(), packet.dst);
      }
      flushing_ = false;
   }
   bool sameSession(unsigned epoch) const { return started() && epoch == epoch_; }
   bool awaitingAdmission() const {
      return transport_.role() == Dmg07Transport::Client && transport_.portIndex() < 0;
   }
   void pollOnce() { if (poll_) poll_(); }
   void setFailure(Failure reason) { if (failure_ == None) failure_ = reason; }
   void noteTransportFailure() {
      if (transport_.failure() == Dmg07Transport::PeerAbort)
         setFailure(RemoteAbort);
      else if (transport_.failure() == Dmg07Transport::LocalAbort)
         setFailure(ProtocolError);
   }
   void fail(Failure reason) {
      if (!started()) return;
      setFailure(reason);
      transport_.abort();
      flush();
   }
   bool pollUntil(unsigned long began, Failure timeout, unsigned epoch) {
      if (!sameSession(epoch) || failed() || resetPending_) return false;
      if (!poll_) { fail(NoPolling); return false; }
      if (now_() - began >= WaitMs) { fail(timeout); return false; }
      pollOnce();
      if (!sameSession(epoch) || failed() || resetPending_) return false;
      if (timeout == ClockTimeout ? !transport_.waitingForPeriod() : transport_.canExchange())
         return true;
      // Do not call the frontend from another thread; the original short
      // wait helper uses a high-resolution timer on Windows and timer slack
      // on supported Linux/Android kernels.
      if (sleep_) sleep_(SleepUs, optimizedWaits_);
      else (void)hb_netpacket_wait::sleep_us(SleepUs, optimizedWaits_);
      return sameSession(epoch) && !failed() && !resetPending_;
   }
   void waitForPeriod(unsigned epoch) {
      unsigned long const began = now_();
      while (sameSession(epoch) && !failed() && !resetPending_
             && transport_.waitingForPeriod())
         if (!pollUntil(began, ClockTimeout, epoch)) break;
   }

   Dmg07Transport transport_;
   NowFn now_;
   SleepFn sleep_;
   bool optimizedWaits_; // sampled once at the start of each netplay room
   retro_netpacket_send_t send_;
   retro_netpacket_poll_receive_t poll_;
   std::deque<Packet> outgoing_;
   bool flushing_, resetPending_;
   Failure failure_;
   bool failureReported_;
   unsigned long admissionStarted_, lastHello_;
   unsigned helloAttempts_, epoch_;
   Dmg07Netpacket(Dmg07Netpacket const &);
   Dmg07Netpacket &operator=(Dmg07Netpacket const &);
};

} // namespace gambatte

#endif
