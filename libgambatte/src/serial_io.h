//
//   Copyright (C) 2007 by sinamas <sinamas at users.sourceforge.net>
//
//   This program is free software; you can redistribute it and/or modify
//   it under the terms of the GNU General Public License version 2 as
//   published by the Free Software Foundation.
//
//   This program is distributed in the hope that it will be useful,
//   but WITHOUT ANY WARRANTY; without even the implied warranty of
//   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//   GNU General Public License version 2 for more details.
//
//   You should have received a copy of the GNU General Public License
//   version 2 along with this program; if not, write to the
//   Free Software Foundation, Inc.,
//   59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.
//

#ifndef SERIAL_IO_H
#define SERIAL_IO_H

namespace gambatte {

class SerialIO
{
	public:
		virtual ~SerialIO() {};

		virtual bool check(unsigned char out, unsigned char& in, bool& fastCgb) = 0;
		virtual unsigned char send(unsigned char data, bool fastCgb) = 0;

		/* Optional, independently clocked accessories (e.g. DMG-07).
		 * Existing cables never opt in and continue to use check()/send().
		 * This opt-in must remain constant while attached to the machine. */
		virtual bool hasExternalClock() const { return false; }

		/* Delay to the first/next complete byte, in normal-speed GB cycles
		 * (4.194304 MHz), regardless of CGB CPU speed. Zero means no
		 * scheduled byte; the core checks again at later event boundaries. */
		virtual unsigned long externalClockPeriod() const { return 0; }

		/* Called once per due byte, including on an unarmed port. The
		 * accessory sees the pre-transfer SB and whether SC is waiting on
		 * an external clock. Return true and set in to deliver a byte if
		 * armed; an unarmed port never receives an IRQ. This is a byte-
		 * completion interface, not a model of the individual eight edges.
		 * cc is the observed CPU cycle counter (including rebases via
		 * ccBase), and doubleSpeed describes the current CPU speed. */
		virtual bool externalClockExchange(unsigned long cc, bool doubleSpeed,
		                unsigned char out, bool armed, unsigned char &in) {
			(void)cc; (void)doubleSpeed; (void)out; (void)armed; (void)in;
			return false;
		}

		/* A reset or state load discontinuity. Accessory state is separate
		 * from the local machine's save state. Notify only: this can be
		 * called outside retro_run, so do not send or poll network here. */
		virtual void externalClockReset() {}

		/** Where this machine's clock stands, and what its serial registers
		  * hold. Called from the top of every pass of CPU::process, so at the
		  * start of every run, before its first instruction, and at every
		  * event boundary; whenever the serial state is brought up to date --
		  * at serial events, on reads and writes of SB, SC and IF, and when
		  * the cycle counter is rebased -- and again after SB or SC is
		  * written, so an implementation that has to place a transfer on a
		  * timeline it shares with another machine can, without having to
		  * guess when the write happened.
		  *
		  * Not only while the machine runs: saving a state calls this twice,
		  * rebasing the cycle counter in between, so cc can also step back.
		  * An implementation that keeps time by cc ignores the calls made
		  * outside its own runs of emulation and takes a smaller cc as a
		  * rebase.
		  *
		  * Not pure, and a no-op by default: a serial link over a socket has
		  * nobody to agree a clock with and wants none of this.
		  *
		  * @param cc cycle counter, in CPU cycles since the last rebase
		  * @param doubleSpeed whether a CPU cycle is currently a half-length one
		  * @param sb SB, 0xFF01, the serial transfer register
		  * @param sc SC, 0xFF02, the serial control register
		  */
		virtual void tick(unsigned long cc, bool doubleSpeed,
		                  unsigned char sb, unsigned char sc) {
			(void)cc; (void)doubleSpeed; (void)sb; (void)sc;
		}

		/* This machine starts a transfer on its internal clock at cc,
		 * ending at end. Returns the byte to shift in as far as it is
		 * known now; incoming() may replace it before end. */
		virtual unsigned char drive(unsigned long cc, unsigned long end,
		                            bool doubleSpeed, unsigned char data,
		                            bool fastCgb) {
			(void)cc; (void)end; (void)doubleSpeed;
			return send(data, fastCgb);
		}

		/* The byte for the transfer drive() started, once known. */
		virtual bool incoming(unsigned long cc, bool doubleSpeed,
		                      unsigned char &in) {
			(void)cc; (void)doubleSpeed; (void)in;
			return false;
		}
		/* Hanbang: Game Boy time (cycles, never reset) just before check()/send() */
		virtual void service(unsigned long cycles, unsigned char out, unsigned char sc) { (void)cycles; (void)out; (void)sc; }
		virtual void setClock(unsigned long cycles) { (void)cycles; }
		/* Hanbang v4bw: Game Boy time this side armed SC for an external-clock byte, told before check() */
		virtual void setArmed(unsigned long cycles) { (void)cycles; }
		/* Hanbang v4bw: cycles the byte check() just took was already due (0 = on time):
		 * its transfer is started that much earlier */
		virtual unsigned long lateCycles() { return 0; }
		/* Hanbang v5ir: Game Boy Color infrared port (FF56). abs = ccBase_ + cc, ds = double speed.
		 * irRead returns true when the other Game Boy's LED is seen (bit 1 then reads 0). */
		virtual void irWrite(unsigned long abs, bool ds, unsigned char val) { (void)abs; (void)ds; (void)val; }
		virtual bool irRead(unsigned long abs, bool ds) { (void)abs; (void)ds; return false; }
		virtual void irTick(unsigned long abs, bool ds) { (void)abs; (void)ds; }
};

}

#endif
