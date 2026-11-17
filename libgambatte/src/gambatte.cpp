/***************************************************************************
 *   Copyright (C) 2007 by Sindre Aamås                                    *
 *   aamas@stud.ntnu.no                                                    *
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License version 2 as     *
 *   published by the Free Software Foundation.                            *
 *                                                                         *
 *   This program is distributed in the hope that it will be useful,       *
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of        *
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         *
 *   GNU General Public License version 2 for more details.                *
 *                                                                         *
 *   You should have received a copy of the GNU General Public License     *
 *   version 2 along with this program; if not, write to the               *
 *   Free Software Foundation, Inc.,                                       *
 *   59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.             *
 ***************************************************************************/
#include "gambatte.h"
#include "cpu.h"
#include "savestate.h"
#include "statesaver.h"
#include "initstate.h"
#include "bootloader.h"
#include <sstream>
#include <cstring>

namespace gambatte {
struct GB::Priv {
	CPU cpu;
	int stateNo;
	unsigned long pacingCarry;
	bool gbaCgbMode;
	
	Priv() : stateNo(1), pacingCarry(0), gbaCgbMode(false) {}

   void full_init(bool clearSram = true);
};
	
GB::GB() : p_(new Priv) {}

GB::~GB() {
	delete p_;
}

long GB::runFor(gambatte::video_pixel_t *const videoBuf, const int pitch,
			gambatte::uint_least32_t *const soundBuf, std::size_t soundBufSize, unsigned &samples) {
	
	p_->cpu.setVideoBuffer(videoBuf, pitch);
	p_->cpu.setSoundBuffer(soundBuf, soundBufSize);
	const long cyclesSinceBlit = p_->cpu.runFor(samples * 2);
	samples = p_->cpu.fillSoundBuffer();
	p_->cpu.mem_.calendarClock().advance(samples);
	
	return cyclesSinceBlit < 0 ? cyclesSinceBlit : static_cast<long>(samples) - (cyclesSinceBlit >> 1);
}
   
/* Static storage is zero-initialised, so a state copied from this one saves 0
 * in every field nothing writes, such as the registers of another mapper, and
 * loads 0 in every field an older state, or setInitState, does not set. */
static SaveState zeroedState;

void GB::Priv::full_init(bool const clearSram) {
   SaveState state(zeroedState);
   
   cpu.setStatePtrs(state);
   setInitState(state, cpu.isCgb(), gbaCgbMode, cpu.mem_.calendarClock().now(), clearSram);

   /* A machine that starts has no blit event to restore: loadState works
    * one out, as for a state from before the event was saved. */
   state.mem.blitTime = disabled_time;
   state.mem.blanklcd = false;
   state.ppu.oamReaderLastChange = SaveState::PPU::oam_reader_last_change_unset;
   
   cpu.mem_.bootloader.reset();
   cpu.mem_.bootloader.set_address_space_start((void*)cpu.rombank0_ptr());
   cpu.mem_.bootloader.load(cpu.isCgb(), gbaCgbMode);

   if (cpu.mem_.bootloader.using_bootloader) {
      uint8_t *ioamhram = (uint8_t*)state.mem.ioamhram.get();
      uint8_t serialctrl = (cpu.isCgb() || gbaCgbMode) ? 0x7C : 0x7E;
      state.cpu.pc = 0x0000;
      // the hw registers must be zeroed out to prevent the logo from being garbled
      std::memset((void*)(ioamhram + 0x100), 0x00, 0x100);
      //init values taken from SameBoy
      ioamhram[0x100] = 0xCF;//joypad initial value
      ioamhram[0x102] = serialctrl;//serialctrl
      ioamhram[0x148] = 0xFC;//object palette 0
      ioamhram[0x149] = 0xFC;//object palette 1
   }

   cpu.loadState(state);

   /* Sachen MMC1 carts need their lock-state overlay installed
    * (or their VRAM logo injected) AFTER the generic state
    * restore has finished, so the MBC's loadState handler can't
    * tear down the overlay based on the default-initialized
    * SaveState fields. For every non-Sachen cart this is a
    * no-op; for Sachen carts it also wires the read-count
    * unlock trigger into the Memory hot path. */
   cpu.mem_.sachenLockSetup(cpu.mem_.bootloader.using_bootloader);
}

void GB::reset() {
   /* Battery-backed SRAM and RTC must persist across a soft reset
    * (matching real-hardware behavior; the cart battery keeps
    * volatile SRAM alive while the console is power-cycled). */
   p_->full_init(false);
}

void GB::setCalendarTime(uint64_t const sec, unsigned long const nsec) {
   p_->cpu.mem_.calendarClock().set(sec,
         static_cast<unsigned long>(uint64_t(nsec) * CalendarClock::samples_per_sec / 1000000000));
}

void GB::clearCalendarTime() {
   p_->cpu.mem_.calendarClock().clear();
}

void GB::setCalendarClockRunning(bool const running) {
   p_->cpu.mem_.calendarClock().setRunning(running);
}

void GB::setInputGetter(InputGetter *getInput) {
	p_->cpu.setInputGetter(getInput);
}

void GB::setBootloaderGetter(bool (*getter)(void* userdata, bool isgbc, uint8_t* data, uint32_t max_size)) {
   p_->cpu.mem_.bootloader.set_bootloader_getter(getter);
}

#ifdef HAVE_NETWORK
void GB::setSerialIO(SerialIO *serial_io) {
	p_->cpu.setSerialIO(serial_io);
}

void GB::setInfraredIO(InfraredIO *infrared_io) {
	p_->cpu.setInfraredIO(infrared_io);
}
#endif

void *GB::savedata_ptr() { return p_->cpu.savedata_ptr(); }
unsigned GB::savedata_size() { return p_->cpu.savedata_size(); }
void *GB::rtcdata_ptr() { return p_->cpu.rtcdata_ptr(); }
unsigned GB::rtcdata_size() { return p_->cpu.rtcdata_size(); }

int GB::load(const void *romdata, unsigned romsize, const unsigned flags) {
	const int failed = p_->cpu.load(romdata, romsize, flags & (FORCE_DMG | FORCE_CGB), flags & MULTICART_COMPAT);
	
   if (!failed) {
      p_->gbaCgbMode = flags & GBA_CGB;
      p_->full_init();
      p_->stateNo = 1;
   }
	
	return failed;
}

bool GB::isCgb() const {
	return p_->cpu.isCgb();
}

bool GB::isLoaded() const {
	/* Previously this unconditionally returned true. The
	 * underlying Cartridge::loaded() reports whether an MBC has
	 * been instantiated, which is a faithful "is a ROM loaded"
	 * signal, so route through to it. */
	return p_->cpu.mem_.loaded();
}

void GB::setDmgPaletteColor(unsigned palNum, unsigned colorNum, unsigned rgb32) {
	p_->cpu.setDmgPaletteColor(palNum, colorNum, rgb32);
}

/* A cartridge has the MBC3 RTC or the HuC3 chip, not both. The calendar
 * clock rides in state fields of the chip it lacks, which earlier builds
 * leave 0 (no clock), so states keep their size. */
static void packCalendar(SaveState &state, bool const huc3) {
   unsigned long const sec = state.calendar.sec;

   if (huc3) {
      state.rtc.dataDh   = sec >> 24 & 0xFF;
      state.rtc.dataDl   = sec >> 16 & 0xFF;
      state.rtc.dataH    = sec >> 8 & 0xFF;
      state.rtc.dataM    = sec & 0xFF;
      state.rtc.haltTime = state.calendar.samples;
   } else {
      state.huc3.dataTime    = sec;
      state.huc3.writingTime = state.calendar.samples;
   }
}

static void unpackCalendar(SaveState &state, bool const huc3) {
   if (huc3) {
      state.calendar.sec = static_cast<unsigned long>(state.rtc.dataDh) << 24
         | static_cast<unsigned long>(state.rtc.dataDl) << 16
         | static_cast<unsigned long>(state.rtc.dataH) << 8
         | state.rtc.dataM;
      state.calendar.samples = state.rtc.haltTime;
   } else {
      state.calendar.sec     = state.huc3.dataTime;
      state.calendar.samples = state.huc3.writingTime;
   }
}

bool GB::loadState(const void *data, size_t size) {
   SaveState state(zeroedState);
   p_->cpu.setStatePtrs(state);

   /* A field the incoming state does not carry keeps the value it starts
    * with. disabled_time is the "this state predates the field" sentinel. */
   state.mem.blitTime = disabled_time;
   state.mem.blanklcd = false;
   state.ppu.oamReaderLastChange = SaveState::PPU::oam_reader_last_change_unset;
#ifdef HAVE_NETWORK
   state.mem.serialize_value = 0xFF;
#endif

   if (StateSaver::loadState(state, data, size)) {
      unpackCalendar(state, p_->cpu.mem_.isHuC3());
      p_->cpu.loadState(state);
      p_->pacingCarry = state.frontend.pacingCarry;
      p_->cpu.mem_.bootloader.choosebank(state.mem.ioamhram.get()[0x150] != 0xFF);
      return true;
   }
   return false;
}

void GB::saveState(void *data) {
   SaveState state(zeroedState);
   p_->cpu.setStatePtrs(state);
   p_->cpu.saveState(state);
   packCalendar(state, p_->cpu.mem_.isHuC3());
   state.frontend.pacingCarry = p_->pacingCarry;
   StateSaver::saveState(state, data);
}

void GB::setPacingCarry(long carry) {
   p_->pacingCarry = static_cast<unsigned long>(carry) & 0xFFFFFFFFul;
}

long GB::pacingCarry() const {
   unsigned long const carry = p_->pacingCarry & 0xFFFFFFFFul;

   return carry & 0x80000000ul
        ? -static_cast<long>((~carry + 1) & 0xFFFFFFFFul)
        : static_cast<long>(carry);
}

size_t GB::stateSize() const {
   SaveState state(zeroedState);
   p_->cpu.setStatePtrs(state);
   p_->cpu.saveState(state);
   return StateSaver::stateSize(state);
}

void GB::setColorCorrection(bool enable) {
   p_->cpu.mem_.display_setColorCorrection(enable);
}

void GB::setColorCorrectionMode(unsigned colorCorrectionMode) {
   p_->cpu.mem_.display_setColorCorrectionMode(colorCorrectionMode);
}

void GB::setColorCorrectionBrightness(float colorCorrectionBrightness) {
   p_->cpu.mem_.display_setColorCorrectionBrightness(colorCorrectionBrightness);
}

void GB::setDarkFilterLevel(unsigned darkFilterLevel) {
   p_->cpu.mem_.display_setDarkFilterLevel(darkFilterLevel);
}

video_pixel_t GB::gbcToRgb32(const unsigned bgr15) {
   return p_->cpu.mem_.display_gbcToRgb32(bgr15);
}


void GB::setGameGenie(const std::string &codes) {
 p_->cpu.setGameGenie(codes);
}

void GB::setGameShark(const std::string &codes) {
 p_->cpu.setGameShark(codes);
}

void GB::clearCheats() {
 p_->cpu.clearCheats();
}

#ifdef __LIBRETRO__
void *GB::vram_ptr() const {
 return p_->cpu.vram_ptr();
}

void *GB::rambank0_ptr() const {
 return p_->cpu.rambank0_ptr();
}

void *GB::rambank1_ptr() const {
 return p_->cpu.rambank1_ptr();
}

void *GB::rambank2_ptr() const {
 return p_->cpu.rambank2_ptr();
}

void *GB::bankedram_ptr() const {
 return p_->cpu.bankedram_ptr();
}

void *GB::rombank0_ptr() const {
 return p_->cpu.rombank0_ptr();
}

void *GB::rombank1_ptr() const {
 return p_->cpu.rombank1_ptr();
}

void *GB::zeropage_ptr() const {
 return p_->cpu.zeropage_ptr();
}

void *GB::oamram_ptr() const {
 return p_->cpu.oamram_ptr();
}
#endif

}

