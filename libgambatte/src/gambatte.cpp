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
	
	return cyclesSinceBlit < 0 ? cyclesSinceBlit : static_cast<long>(samples) - (cyclesSinceBlit >> 1);
}
   
/* Static storage is zero-initialised, so a state copied from this one saves 0
 * in every field nothing writes, such as the registers of another mapper, and
 * loads 0 in every field an older state, or setInitState, does not set. */
static SaveState zeroedState;

void GB::Priv::full_init(bool const clearSram) {
   SaveState state(zeroedState);
   
   cpu.setStatePtrs(state);
   setInitState(state, cpu.isCgb(), gbaCgbMode, clearSram);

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
   /* full_init() reloads the boot ROM and snapshots ROM bank 0 as the
    * cartridge backup. A reset before the FF50 write would snapshot the
    * boot ROM overlay instead, and the cartridge bytes under it
    * (0000-00FF, on CGB also 0200-08FF) would never come back. Put the
    * cartridge back first; this does nothing once the boot ROM is
    * unmapped or when none is used. */
   p_->cpu.mem_.bootloader.call_FF50();

   /* Battery-backed SRAM and RTC must persist across a soft reset
    * (matching real-hardware behavior; the cart battery keeps
    * volatile SRAM alive while the console is power-cycled). */
   p_->full_init(false);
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

