#ifndef GAMBATTE_DMG07_HUB_H
#define GAMBATTE_DMG07_HUB_H

/* Byte-level model of the Nintendo DMG-07 adapter.
 * Distributed under the GNU GPL version 2, like Gambatte (see COPYING).
 *
 * Protocol: Shonumi, Dan Docs, DMG-07, and Edge of Emulation #9:
 *   https://shonumi.github.io/dandocs.html
 *   https://shonumi.github.io/articles/art9.html
 * Timing and sync-phase observations cross-checked against Tim Oelrichs's
 * DoubleCherryGB and bbbbbr's hardware measurements referenced therein:
 *   https://github.com/TimOelrichs/doublecherryGB-libretro
 *   https://github.com/bbbbbr/gbdk-gb-4-player/tree/main/hardware_data_and_notes/logic_analyzer_captures
 *
 * This deliberately contains no sockets, Libretro calls, ROM detection or
 * emulated CPU state. One owner (the netplay host) advances it once for each
 * simultaneous exchange of four bytes. A transport can inspect the bytes
 * before asking the four participants for their replies.
 *
 * Compatibility model, not bit-exact hardware emulation: initial buffered
 * bytes are zero, the sync pause is approximated, and exact timings for
 * other RATE/SIZE pairs and return-to-ping latency are not established.
 */

#include <stdint.h>
#include <string.h>

namespace gambatte {

class Dmg07Hub {
public:
   enum Phase { Ping, Sync, Data };
   enum { PortCount = 4, MaxPacketSize = 255, MaxReplySamples = MaxPacketSize + 1, MaxGroupSize = PortCount * MaxPacketSize };
   typedef uint8_t Byte;
   typedef uint8_t Ports; // Port 1 is bit 0, port 4 is bit 3.

   Dmg07Hub() : plugged_(0) { reset(); }

   void reset() {
      phase_ = Ping;
      ready_ = starting_ = session_ = 0;
      memset(pingStep_, 0, sizeof pingStep_);
      memset(ackAge_, 0, sizeof ackAge_);
      pendingRate_ = 0;
      position_ = syncCount_ = startRun_ = stopRun_ = restartIn_ = 0;
      size_ = rate_ = 0;
      initialData_ = false;
      nextDelay_ = pingInterval(false);
      memset(collected_, 0, sizeof collected_);
      memset(buffered_, 0, sizeof buffered_);
   }

   // A physical/netplay link is distinct from a game's protocol ACK.
   // Slot numbers never change if another player leaves. A caller should
   // admit new physical ports only in Ping; they cannot become active in Data.
   void setPorts(Ports ports) {
      plugged_ = ports & 0x0F;
      ready_ &= plugged_;
      for (unsigned port = 0; port < PortCount; ++port) {
         if (!(plugged_ & (1u << port))) {
            pingStep_[port] = ackAge_[port] = 0;
            if (port == 0 && phase_ == Ping) size_ = rate_ = pendingRate_ = 0;
         }
      }
      starting_ &= plugged_;
      session_ &= plugged_;
   }

   Phase phase() const { return phase_; }
   Ports ports() const { return plugged_; }
   Ports readyPorts() const { return ready_; }
   Ports sessionPorts() const { return session_; }
   bool canJoin() const { return phase_ == Ping && startRun_ == 0; }
   unsigned packetSize() const { return size_; }
   unsigned rate() const { return rate_; }
   unsigned phasePosition() const { return phase_ == Sync ? syncCount_ : position_; }
   // Time from the last completed exchange to the next, in 4.194304 MHz
   // base Game Boy cycles, independent of host OS or CGB double speed.
   uint32_t nextDelayCycles() const { return nextDelay_; }

   bool atPingBoundary() const { return canJoin() && position_ == 0; }

   // A broadcast group returns bytes collected in a PREVIOUS group. Its
   // complete outgoing contents and cadence are therefore known up front.
   // A pending restart can shorten the next group; do not announce any
   // bytes beyond the point where the clock returns to the ping phase.
   unsigned previewDataGroup(Byte (&bytes)[MaxGroupSize], unsigned &collect,
                             uint32_t &spacing, uint32_t &after) const {
      // Broadcast groups start one round BEFORE the Game Boys put their
      // first contribution byte on the bus. The final CC is position zero
      // of the initial block, but its reply still belongs to the handshake.
      // The first plan contains the remaining 4*SIZE-1 clocks; normal groups
      // contain all 4*SIZE clocks.
      if (phase_ != Data || (position_ != 0 && !(initialData_ && position_ == 1)))
         return 0;
      unsigned count = 4 * size_ - position_;
      if (restartIn_ && restartIn_ < count)
         count = restartIn_;
      // In normal groups collect positions 0..SIZE, ignoring position zero.
      // During initial fill a SIZE prefix includes all remaining samples.
      const unsigned prefix = size_ + (initialData_ ? 0u : 1u);
      collect = prefix < count ? prefix : count;
      for (unsigned i = 0; i < count; ++i) {
         const unsigned round = position_ + i;
         bytes[i] = buffered_[round / size_][round % size_];
      }
      spacing = dataInterval(false);
      after = restartIn_ && restartIn_ <= count ? pingInterval(false) : dataInterval(true);
      return count;
   }

   // If the duration after a single ping/sync byte follows from the present
   // state, advertise it before any network reply. Otherwise the transport
   // must obtain the next plan before letting the local clock advance.
   uint32_t singleAfterHint() const {
      if (phase_ == Ping) {
         if (position_ == 3)
            return pingInterval(true);
         if (startRun_ == 3)
            return 0; // the master's next byte may enter Sync instead
         return pingInterval(false);
      }
      if (phase_ == Sync) {
         if (syncCount_ == 3)
            return static_cast<uint32_t>(size_) * (3 * pingInterval(false) + pingInterval(true));
         if (syncCount_ == 4)
            return dataInterval(false);
         return pingInterval(false);
      }
      return 0;
   }

   // A peek is pure: all four results belong to the same adapter clock round.
   // The caller should ignore a result for a port whose SC is not armed.
   void output(Byte (&toGb)[PortCount]) const {
      for (unsigned port = 0; port < PortCount; ++port) {
         if (phase_ == Ping)
            toGb[port] = position_ ? static_cast<Byte>((ready_ << 4) | (port + 1)) : 0xFE;
         else if (phase_ == Sync)
            toGb[port] = 0xCC;
         else {
            // Every Game Boy, including the source, receives the same
            // previous group in physical slot order.
            const unsigned source = position_ / size_;
            const unsigned offset = position_ % size_;
            toGb[port] = buffered_[source][offset];
         }
      }
   }

   // Commit exactly one round, with outgoing bytes sampled from SB BEFORE
   // receiving output(). armed marks the ports actually participating on SC's
   // external clock. Absent/unarmed ports cannot acknowledge or contribute.
   void advance(const Byte (&fromGb)[PortCount], Ports armed) {
      const Ports valid = armed & plugged_;
      switch (phase_) {
      case Ping: advancePing(fromGb, valid); break;
      case Sync: advanceSync(); break;
      case Data: advanceData(fromGb, valid); break;
      }
   }

private:
   static uint32_t usToCycles(unsigned us) {
      return static_cast<uint32_t>((static_cast<uint64_t>(us) * 4194304 + 500000) / 1000000);
   }

   // Byte-to-byte spacing, including the short active transfer time.
   // Measured reference cadence: 2.585 ms within ping, 12.418 ms between pings.
   static uint32_t pingInterval(bool groupEnd) {
      return usToCycles(groupEnd ? 12418 : 2585);
   }

   uint32_t dataInterval(bool groupEnd) const {
      // Measured hardware configurations reported by DoubleCherryGB.
      // Match the negotiated parameters, not the ROM's name.
      if (size_ == 4 && rate_ == 0x28)
         return usToCycles(groupEnd ? 6820 : 1219);
      if (size_ == 1 && rate_ == 0xFF)
         return usToCycles(groupEnd ? 24229 : 2586);
      // DoubleCherryGB's 1722/2105 us idle intervals plus the 128 us
      // active byte transfer. Top Ranking Tennis negotiates this pair.
      if (size_ == 3 && rate_ == 0x85)
         return usToCycles(groupEnd ? 2233 : 1850);
      // F1 Pole Position / World Circuit Series: 881/1864 us idle,
      // plus the 128 us active transfer, as listed by DoubleCherryGB.
      // RATE=0 is a valid negotiated rate, not an uninitialized value.
      if (size_ == 4 && rate_ == 0x00)
         return usToCycles(groupEnd ? 1992 : 1009);
      // Dan Docs' clock formula, without a measured inter-packet gap for
      // these other combinations. Compatibility fallback, not measured.
      return 8u * (512u + 6u * rate_);
   }

   void enterSync() {
      phase_ = Sync;
      session_ = starting_ & plugged_;
      position_ = syncCount_ = startRun_ = 0;
      nextDelay_ = pingInterval(true);
   }

   void advancePing(const Byte (&fromGb)[PortCount], Ports valid) {
      // Recognize a start request from physical port 1 only. Preserve the
      // preceding acknowledged topology across the four start-command bytes.
      bool startByte = false;
      if (valid & 1) {
         const Byte master = fromGb[0];
         // RATE and SIZE legitimately accept 0xAA. Recognize a new command
         // while waiting for ACKs, or continue an already started command.
         // This follows the reply stream, not the outgoing ping position.
         if (master == 0xAA && (startRun_ || pingStep_[0] < 2)) {
            startByte = true;
            if (!startRun_)
               starting_ = ready_;
            ++startRun_;
         } else if (master == 0 && startRun_ == 3) {
            startByte = true;
            ++startRun_;
         } else {
            startRun_ = 0;
         }
         // With delayed replies a real master sends AA at the three
         // status clocks (positions 1..3). Start CC on the next ping
         // boundary, NOT after another FE: the fourth AA/00 is sampled
         // together with that first CC. In the non-delayed alignment the
         // complete four-byte command already ends on the boundary.
         // Keep the four-byte recognition fallback for other alignments.
         if (startRun_ == 4 || (startRun_ == 3 && position_ == 3)) {
            if ((starting_ & 1) && size_ != 0) {
               enterSync();
               return;
            }
            startRun_ = 0;
         }
      } else {
         startRun_ = 0;
      }

      // The reply is sampled before the current outgoing byte arrives at
      // the Game Boy. F-1 Race responds to FE on the NEXT round: the
      // repeating outgoing FE/STAT/STAT/STAT sees incoming SIZE/88/88/RATE.
      // Parse each armed port's byte stream independently, including across
      // the outgoing ping boundary. Accept both alignments without rotating
      // or delaying the adapter's own clock.
      if (!startByte) {
         for (unsigned port = 0; port < PortCount; ++port) {
            const Ports bit = static_cast<Ports>(1u << port);
            if (!(valid & bit)) {
               pingStep_[port] = ackAge_[port] = 0;
               ready_ &= ~bit;
               if (port == 0) size_ = rate_ = pendingRate_ = 0;
               continue;
            }

            bool acknowledged = false;
            const Byte reply = fromGb[port];
            switch (pingStep_[port]) {
            case 0:
               if (reply == 0x88) pingStep_[port] = 1;
               break;
            case 1:
               if (reply == 0x88) {
                  pingStep_[port] = 2;
                  ready_ |= bit;
                  acknowledged = true;
               } else {
                  pingStep_[port] = 0;
               }
               break;
            case 2:
               if (port == 0) pendingRate_ = reply;
               pingStep_[port] = 3;
               break;
            case 3:
               if (port == 0) {
                  rate_ = pendingRate_;
                  size_ = reply;
               }
               pingStep_[port] = 0;
               break;
            }

            // Refresh on each pair of ACKs, not at a fixed outgoing phase.
            // A missing/unarmed port must not remain marked ready forever.
            if (acknowledged) {
               ackAge_[port] = 0;
            } else if ((ready_ & bit) && ++ackAge_[port] >= 4) {
               ready_ &= ~bit;
               if (port == 0) size_ = rate_ = pendingRate_ = 0;
            }
         }
      }
      position_ = (position_ + 1) % 4;
      nextDelay_ = pingInterval(position_ == 0);
   }

   void advanceSync() {
      // Four sync bytes followed by a quiet settling interval and a final
      // marker (the observed DoubleCherryGB-compatible startup sequence).
      ++syncCount_;
      if (syncCount_ == 4) {
         nextDelay_ = static_cast<uint32_t>(size_) * (3 * pingInterval(false) + pingInterval(true));
      } else if (syncCount_ == 5) {
         phase_ = Data;
         // The last CC replaces the first clock of the initial broadcast.
         // Its outgoing reply is still handshake data, not a payload. Start
         // collecting at the next clock (position 1), then complete the
         // 4*SIZE-1 remaining zero-filled rounds. In normal groups the
         // payload starts one clock after the first broadcast byte.
         // Verified with real emulated F-1 Race, Trax and Top Ranking Tennis.
         position_ = 1;
         initialData_ = true;
         stopRun_ = restartIn_ = 0;
         memset(collected_, 0, sizeof collected_);
         memset(buffered_, 0, sizeof buffered_);
         nextDelay_ = dataInterval(false);
      } else {
         nextDelay_ = pingInterval(false);
      }
   }

   void advanceData(const Byte (&fromGb)[PortCount], Ports valid) {
      const unsigned group = 4 * size_;
      const Ports active = valid & session_;
      if (position_ > 0 && position_ <= size_) {
         for (unsigned port = 0; port < PortCount; ++port) {
            const Ports bit = static_cast<Ports>(1u << port);
            collected_[port][position_ - 1] = (active & bit) ? fromGb[port] : 0;
         }
      }

      // Documented return-to-ping requests are FF FF FF FF or FF FF FF 00,
      // sent by the master. Keep distributing the old block for one group
      // before returning to discovery. The exact physical delay is uncertain.
      if (!restartIn_) {
         if (active & 1) {
            if (fromGb[0] == 0xFF) {
               if (++stopRun_ == 4)
                  restartIn_ = group + 1;
            } else {
               if (stopRun_ == 3 && fromGb[0] == 0)
                  restartIn_ = group + 1;
               stopRun_ = 0;
            }
         } else {
            stopRun_ = 0;
         }
      }
      if (++position_ == group) {
         memcpy(buffered_, collected_, sizeof buffered_);
         memset(collected_, 0, sizeof collected_);
         position_ = 0;
         initialData_ = false;
      }
      nextDelay_ = dataInterval(position_ == 0);
      if (restartIn_ && --restartIn_ == 0)
         reset();
   }

   Phase phase_;
   bool initialData_;
   Ports plugged_, ready_, starting_, session_;
   Byte pingStep_[PortCount], ackAge_[PortCount], pendingRate_;
   unsigned position_, syncCount_, startRun_, stopRun_, restartIn_;
   Byte size_, rate_;
   uint32_t nextDelay_;
   Byte collected_[PortCount][MaxPacketSize];
   Byte buffered_[PortCount][MaxPacketSize];
};

} // namespace gambatte

#endif
