#ifndef _LINK_SERIAL_H
#define _LINK_SERIAL_H

#include <gambatte.h>
#include <stdint.h>

#include <libretro.h>

#include "link_port_base.h"

/* Twice 4194304, the Game Boy's normal CPU clock. See LinkPortBase::now_. */
#define LINK_SERIAL_CLOCK_RATE 8388608

/* A Game Boy link cable carried by the frontend's link bus.
 *
 * NetSerial's job done without a socket. The network version works and is the
 * only way two frontends on two machines can be joined, but it pays for that
 * with a blocking socket read in the middle of the emulation loop and with a
 * wire protocol that has no shared clock: whichever end asks first waits for
 * the other, and how long it waits is wall-clock luck. Two cores in ONE
 * process can do better, and have to -- a frontend that draws every handheld
 * into one frame cannot afford one of them stalling on a socket, and a netplay
 * session replaying the same inputs on two peers has to reach the same answer
 * both times.
 *
 * What a core cannot do is find the other core by itself. A frontend that runs
 * several at once generally loads each from its own copy of the shared library,
 * so two Game Boys share no globals whatsoever; the frontend is the only thing
 * they have in common, which is why the bus lives there and is reached through
 * RETRO_ENVIRONMENT_GET_LINK_INTERFACE.
 *
 * WHAT CROSSES. Whichever unit selects the internal clock (SC bit 0) drives
 * the transfer. It sends LS_CLOCK with its byte, a sequence number and the
 * ticks left until its transfer ends. A peer armed when that lands takes the
 * byte and answers with LS_REPLY, carrying its own byte, only if the reply
 * lands before the clocking end's transfer ends; otherwise it takes no part,
 * and both ends see what an unarmed peer gives. The clocking end shifts the
 * reply in as it lands, so each end waits on the other exactly as the
 * hardware does, both directions being late by the same promise. LS_STATE
 * says whether a machine is armed, which only shortens the horizon.
 *
 * WHAT DOES NOT. The four-player adapter, the Super Game Boy's link and the
 * Game Boy Printer are not carried: gambatte emulates none of them, and a bus
 * that quietly joined three Game Boys would produce transfers no real cable
 * could. Anything past a pair is refused, and both machines fall back to the
 * 0xFF an unanswered cable gives.
 */
class LinkSerial : public gambatte::SerialIO, public LinkPortBase
{
	public:
		LinkSerial();
		virtual ~LinkSerial();

		/* The console's reset button. The cable stays plugged in and the link
		 * keeps its ticks, its promise, the messages received and what the
		 * peer last latched; only this machine's own side of the wire starts
		 * again, with its registers. */
		void reset();

		/* LinkPort. */
		virtual void ask(uint64_t tick, uint64_t frameEnd, uint64_t &safe, uint64_t &request);
		virtual uint64_t dueAt() const;
		virtual void running(uint64_t tick);
		virtual void stopped();
		virtual void saveState(LinkStateOut &out) const;
		virtual void loadState(LinkStateIn &in);
		virtual void forget();

		/* SerialIO. */
		virtual bool check(unsigned char out, unsigned char &in, bool &fastCgb);
		virtual unsigned char send(unsigned char data, bool fastCgb);
		virtual void tick(unsigned long cc, bool doubleSpeed,
		                  unsigned char sb, unsigned char sc);
		virtual unsigned char drive(unsigned long cc, unsigned long end,
		                            bool doubleSpeed, unsigned char data,
		                            bool fastCgb);
		virtual bool incoming(unsigned long cc, bool doubleSpeed,
		                      unsigned char &in);

	protected:
		/* LinkPortBase. */
		virtual void attached();
		virtual void detached();
		virtual bool carries(unsigned count);
		virtual void membership();
		virtual void received(uint64_t tick, unsigned from,
		                      const unsigned char *data, size_t len);
		virtual void due();

	private:
		/* A message from a peer, held until this machine's clock reaches the
		 * tick it lands at. */
		struct Pending
		{
			uint64_t tick;
			unsigned char type;
			unsigned char sb;
			unsigned char flags;
			unsigned char seq;
			unsigned span;
		};

		enum { PENDING_MAX = 16 };

		void publish(unsigned char sc);
		void queue(const Pending &msg);
		void apply(const Pending &msg);
		void applyDue();
		void settle();
		uint64_t transferTicks(bool fastCgb) const;
		void clocked(uint64_t tick);
		bool inUse() const;
		void wire(uint64_t tick, unsigned char type, unsigned char sb,
		          unsigned char flags, unsigned char seq, unsigned span);

		/* Double speed at the last reading of the cycle counter. */
		bool doubleSpeed_;

		/* The first report of a chunk, where a peer's clock is taken. */
		bool atStart_;
		bool checkable_;

		/* How far ahead this machine promises to originate nothing. */
		uint64_t horizon_;

		/* What keeps the horizon short: the last transfer ran fast, a clock
		 * crossed lately, or either end is armed. */
		bool fastSeen_;
		uint64_t lastClock_;
		bool clockSeen_;
		bool peerArmed_;
		bool selfArmed_;

		/* The armed flag last published. */
		unsigned char lastFlags_;
		bool published_;

		/* A transfer this machine is shifting, either end. */
		uint64_t busyUntil_;
		bool busy_;

		/* A peer's clock, waiting for this machine to reach it. */
		bool clockReady_;
		uint64_t clockAt_;
		uint64_t clockEnd_;
		unsigned char clockSb_;
		unsigned char clockSeq_;
		bool clockFast_;

		/* The transfer this machine clocks: its sequence number, its end,
		 * and the peer's byte once its reply has landed. */
		unsigned char seq_;
		bool xfer_;
		unsigned char xferSeq_;
		uint64_t xferEnd_;
		bool replied_;
		unsigned char reply_;

		Pending pending_[PENDING_MAX];
		unsigned pendingCount_;
};

#endif
