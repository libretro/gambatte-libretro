//
//   Copyright (C) 2008 by sinamas <sinamas at users.sourceforge.net>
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

#ifndef SAVESTATE_H
#define SAVESTATE_H

#include <stddef.h>
#include <cstddef>

namespace gambatte {

class SaverList;

struct SaveState {
	template<typename T>
	class Ptr {
	public:
		Ptr() : ptr(0), size_(0) {}
		T* get() const { return ptr; }
		std::size_t size() const { return size_; }
		void set(T *p, std::size_t size) { ptr = p; size_ = size; }

		friend class SaverList;
		friend void setInitState(SaveState &, bool, bool, unsigned long, bool);

	private:
		T *ptr;
		std::size_t size_;
	};

	struct CPU {
		unsigned long cycleCounter;
		unsigned short pc;
		unsigned short sp;
		unsigned char a;
		unsigned char b;
		unsigned char c;
		unsigned char d;
		unsigned char e;
		unsigned char f;
		unsigned char h;
		unsigned char l;
		bool skip;
	} cpu;

	struct Mem {
		Ptr<unsigned char> vram;
		Ptr<unsigned char> sram;
		Ptr<unsigned char> wram;
		Ptr<unsigned char> ioamhram;
		unsigned long divLastUpdate;
		unsigned long timaLastUpdate;
		unsigned long tmatime;
		unsigned long nextSerialtime;
		unsigned long lastOamDmaUpdate;
		unsigned long minIntTime;
		unsigned long unhaltTime;
		/* The blit event's time and the blank-LCD flag are the frame
		 * boundary itself: the event decides when retro_run returns a
		 * frame, and blanklcd_ decides whether the next one paints. Both
		 * were left out of the state and rebuilt on load, which a machine
		 * with its LCD off cannot survive -- it resumes a frame out of
		 * step with the run the state came from. A state written before
		 * these existed carries neither; blitTime then arrives as the
		 * sentinel below and the old reconstruction is used. */
		unsigned long blitTime;
		unsigned short rombank;
		unsigned short dmaSource;
		unsigned short dmaDestination;
		unsigned char rambank;
		unsigned char oamDmaPos;
		unsigned char HuC3RAMflag;
		unsigned char sachenOuterMask;
		/* Sachen MMC1: count of CPU reads of 0x0100..0x01FF observed
		 * while the cartridge is in its boot-time locked state.
		 * Preserved so a savestate captured mid-bootstrap restores
		 * the cart to exactly the right point in its 48-reads-to-
		 * unlock sequence; without it, a mid-boot save would resume
		 * with count=0 and unlock 48 reads too late, breaking the
		 * bootstrap's verify pass. Unused (and zero) for every
		 * non-Sachen cartridge. */
		unsigned char sachenLockCount;
#ifdef HAVE_NETWORK
		unsigned char serialize_value;
		bool serialize_is_fastcgb;
#endif
		bool IME;
		bool halted;
		bool enableRam;
		bool rambankMode;
		bool hdmaTransfer;
		bool blanklcd;
	} mem;

	struct PPU {
		Ptr<unsigned char> bgpData;
		Ptr<unsigned char> objpData;
		//SpriteMapper::OamReader
		Ptr<unsigned char> oamReaderBuf;
		Ptr<bool> oamReaderSzbuf;
      unsigned char dmgPalette[8 * 3];
      
		unsigned long videoCycles;
		unsigned long enableDisplayM0Time;
		/* Where the OAM reader last saw OAM change, or 0xFF for nowhere.
		 * A state written before it was saved carries
		 * oam_reader_last_change_unset, and the reader rescans as it did. */
		enum { oam_reader_last_change_unset = 0xFE };
		unsigned char oamReaderLastChange;
		unsigned short lastM0Time;
		unsigned short nextM0Irq;
		unsigned short tileword;
		unsigned short ntileword;
		unsigned char spAttribList[10];
		unsigned char spByte0List[10];
		unsigned char spByte1List[10];
		unsigned char winYPos;
		unsigned char xpos;
		unsigned char endx;
		unsigned char reg0;
		unsigned char reg1;
		unsigned char attrib;
		unsigned char nattrib;
		unsigned char state;
		unsigned char nextSprite;
		unsigned char currentSprite;
		unsigned char lyc;
		unsigned char m0lyc;
		unsigned char oldWy;
		unsigned char winDrawState;
		unsigned char wscx;
		bool weMaster;
		bool pendingLcdstatIrq;
	} ppu;

	struct SPU {
		struct Duty {
			unsigned long nextPosUpdate;
			unsigned char nr3;
			unsigned char pos;
			bool high;
		};

		struct Env {
			unsigned long counter;
			unsigned char volume;
		};

		struct LCounter {
			unsigned long counter;
			unsigned short lengthCounter;
		};

		struct {
			struct {
				unsigned long counter;
				unsigned short shadow;
				unsigned char nr0;
				bool negging;
			} sweep;
			Duty duty;
			Env env;
			LCounter lcounter;
			unsigned char nr4;
			bool master;
		} ch1;

		struct {
			Duty duty;
			Env env;
			LCounter lcounter;
			unsigned char nr4;
			bool master;
		} ch2;

		struct {
			Ptr<unsigned char> waveRam;
			LCounter lcounter;
			unsigned long waveCounter;
			unsigned long lastReadTime;
			unsigned char nr3;
			unsigned char nr4;
			unsigned char wavePos;
			unsigned char sampleBuf;
			bool master;
		} ch3;

		struct {
			struct {
				unsigned long counter;
				unsigned short reg;
			} lfsr;
			Env env;
			LCounter lcounter;
			unsigned char nr4;
			bool master;
		} ch4;

		unsigned long cycleCounter;
	} spu;

	struct RTC {
		unsigned long baseTime;
		unsigned long haltTime;
		unsigned char dataDh;
		unsigned char dataDl;
		unsigned char dataH;
		unsigned char dataM;
		unsigned char dataS;
		bool lastLatchData;
	} rtc;

	struct HuC3 {
		unsigned long baseTime;
		unsigned long haltTime;
		unsigned long dataTime;
		unsigned long writingTime;
		unsigned long irBaseCycle;
		bool halted;
		unsigned char shift;
		unsigned char ramValue;
		unsigned char modeflag;
		bool irReceivingPulse;
	} huc3;

	/* The frontend's frame pacing, which decides whether a frontend frame
	 * runs the machine or repeats the last picture: part of the timeline, so a
	 * load resumes the same schedule. 0 in a state written before it. */
	struct Frontend {
		unsigned long pacingCarry;
	} frontend;

	// No labels of its own: GB::saveState puts it in the fields of the
	// RTC chip the cartridge lacks.
	struct Calendar {
		unsigned long sec;
		unsigned long samples;
	} calendar;
};

}

#endif
