/* Exercise the actual Gambatte CPU, serial registers and IRQ scheduler with
 * synthetic diagnostic ROMs. No external ROMs, BIOS or network required. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "gambatte.h"
#include "dmg07_hub.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <vector>

namespace {

typedef unsigned char Byte;

struct Rom {
   std::vector<Byte> bytes;
   unsigned at;
   Rom() : bytes(0x8000, 0), at(0x150) {
      bytes[0x100] = 0;
      bytes[0x101] = 0xC3; // JP $0150
      bytes[0x102] = 0x50;
      bytes[0x103] = 0x01;
      memcpy(&bytes[0x134], "DMG07CLOCK", 10);
      bytes[0x143] = 0x80; // CGB enhanced; can also run as DMG.
      Byte sum = 0;
      for (unsigned i = 0x134; i <= 0x14C; ++i)
         sum = static_cast<Byte>(sum - bytes[i] - 1);
      bytes[0x14D] = sum;
   }
   void emit(Byte a) { bytes[at++] = a; }
   void emit(Byte a, Byte b) { emit(a); emit(b); }
   void emit(Byte a, Byte b, Byte c) { emit(a); emit(b); emit(c); }
   void store(unsigned addr) { emit(0xEA, addr & 0xFF, addr >> 8); }
   void writeReg(Byte reg, Byte value) { emit(0x3E, value, 0xE0); emit(reg); }
   void readReg(Byte reg) { emit(0xF0, reg); }
   void program(const std::vector<Byte> &out, bool halt, bool doubleSpeed, bool internal) {
      emit(0xF3); // DI (HALT with IME=0 resumes on a pending enabled IRQ).
      emit(0x31, 0xFF, 0xDF); // LD SP,$DFFF
      emit(0xAF); store(0xC0F0); // clear done flag
      if (doubleSpeed) {
         writeReg(0x4D, 1); // KEY1
         emit(0x10, 0x00); // STOP -> CGB double speed
      }
      emit(0x3E, 8); store(0xFFFF); // IE: only serial IRQ
      for (unsigned i = 0; i < out.size(); ++i) {
         writeReg(0x0F, 0); // clear IF before arming
         writeReg(0x01, out[i]);
         writeReg(0x02, internal ? 0x81 : 0x80);
         if (halt)
            emit(0x76);
         // Poll SC until the transfer is complete (also check after HALT).
         readReg(0x02); emit(0xE6, 0x80); emit(0x20, 0xFA);
         readReg(0x01); store(0xC100 + i);
         readReg(0x02); store(0xC180 + i);
         readReg(0x0F); emit(0xE6, 8); store(0xC200 + i);
      }
      emit(0x3E, 0xA5); store(0xC0F0);
      emit(0x18, 0xFE); // JR $ (no further serial activity)
      assert(at < bytes.size());
   }
};

static bool noBios(void *, bool, uint8_t *, uint32_t) { return false; }

static void load(gambatte::GB &gb, Rom const &rom, bool cgb) {
   gb.setBootloaderGetter(noBios);
   assert(gb.load(&rom.bytes[0], rom.bytes.size(), cgb ? gambatte::GB::FORCE_CGB : gambatte::GB::FORCE_DMG) == 0);
}

static void run(gambatte::GB &gb, unsigned runs) {
   static gambatte::video_pixel_t video[160 * 144];
   static gambatte::uint_least32_t sound[40000];
   for (unsigned i = 0; i < runs; ++i) {
      unsigned samples = 4096;
      gb.runFor(video, 160, sound, sizeof sound / sizeof sound[0], samples);
   }
}

static const Byte *ram(gambatte::GB &gb) {
   return static_cast<const Byte *>(gb.rambank0_ptr());
}

static void waitDone(gambatte::GB &gb) {
   for (unsigned i = 0; i < 1000; ++i) {
      run(gb, 1);
      if (ram(gb)[0x0F0] == 0xA5)
         return;
   }
   fprintf(stderr, "Diagnostic ROM did not finish\n");
   assert(false);
}

static void verify(gambatte::GB &gb, std::vector<Byte> const &expected) {
   assert(ram(gb)[0x0F0] == 0xA5);
   for (unsigned i = 0; i < expected.size(); ++i) {
      if (ram(gb)[0x100 + i] != expected[i])
         fprintf(stderr, "Byte %u: got %02X expected %02X\n", i, ram(gb)[0x100 + i], expected[i]);
      assert(ram(gb)[0x100 + i] == expected[i]);
      assert((ram(gb)[0x180 + i] & 0x80) == 0); // SC start bit cleared
      assert(ram(gb)[0x200 + i] == 8); // serial IF asserted
   }
}

struct Clock : gambatte::SerialIO {
   unsigned ticks, armedTicks, unarmedTicks, resets, legacyChecks, legacySends;
   bool seenDouble, timingOk, lastDouble, haveLast;
   unsigned long lastCycle;
   gambatte::GB *detach;
   Clock() : ticks(0), armedTicks(0), unarmedTicks(0), resets(0),
      legacyChecks(0), legacySends(0), seenDouble(false), timingOk(true), lastDouble(false),
      haveLast(false), lastCycle(0), detach(0) {}
   bool check(Byte, Byte &, bool &) { ++legacyChecks; return false; }
   Byte send(Byte, bool) { ++legacySends; return 0xFF; }
   bool hasExternalClock() const { return true; }
   unsigned long externalClockPeriod() const { return 2048; }
   bool externalClockExchange(unsigned long cc, bool ds, Byte out, bool armed, Byte &in) {
      ++ticks;
      seenDouble |= ds;
      if (haveLast && lastDouble == ds) {
         unsigned long const delta = cc - lastCycle;
         unsigned long const expected = 2048ul << ds;
         // CPU events may be processed at the end of an instruction.
         if (delta + 32 < expected || delta > expected + 32) {
            fprintf(stderr, "Clock gap %lu, expected %lu (ds=%d)\n", delta, expected, ds);
            timingOk = false;
         }
      }
      haveLast = true;
      lastDouble = ds;
      lastCycle = cc;
      if (!armed) { ++unarmedTicks; return false; }
      assert(out == 0x20 + armedTicks);
      in = static_cast<Byte>(0xA0 + armedTicks++);
      if (detach)
         detach->setSerialIO(0);
      return true;
   }
   void externalClockReset() { ++resets; haveLast = false; armedTicks = 0; }
};

static std::vector<Byte> sequence(Byte first, unsigned length) {
   std::vector<Byte> result;
   for (unsigned i = 0; i < length; ++i)
      result.push_back(static_cast<Byte>(first + i));
   return result;
}

static void checkClock(bool halt, bool ds) {
   Rom rom;
   rom.program(sequence(0x20, 16), halt, ds, false);
   Clock device;
   gambatte::GB gb;
   load(gb, rom, ds);
   gb.setSerialIO(&device);
   waitDone(gb);
   verify(gb, sequence(0xA0, 16));
   assert(device.armedTicks == 16 && device.timingOk);
   assert(device.seenDouble == ds);
   assert(!device.legacyChecks && !device.legacySends);
   run(gb, 4);
   assert(device.unarmedTicks > 0);

   // Saving rebases CC but must not generate a byte or reset the adapter.
   unsigned const before = device.ticks;
   std::vector<Byte> state(gb.stateSize());
   gb.saveState(&state[0]);
   assert(device.ticks == before && device.resets == 0);
   gb.setSerialIO(&device); // Reapplying the same accessory preserves phase.
   run(gb, 4);
   assert(device.ticks > before && device.timingOk);
   assert(gb.loadState(&state[0], state.size()) && device.resets == 1);
   gb.reset();
   assert(device.resets == 2);
   waitDone(gb);
   verify(gb, sequence(0xA0, 16));
   assert(device.armedTicks == 16 && device.timingOk);
   unsigned const beforeDetach = device.ticks;
   gb.setSerialIO(0);
   run(gb, 4);
   assert(device.ticks == beforeDetach);
}

static void checkDetachDuringExchange() {
   Rom rom; rom.program(sequence(0x20, 1), false, false, false);
   Clock device;
   gambatte::GB gb;
   load(gb, rom, false);
   device.detach = &gb;
   gb.setSerialIO(&device);
   run(gb, 20);
   assert(device.armedTicks == 1);
   assert(ram(gb)[0x0F0] != 0xA5); // detach revoked the reply
   const unsigned ticks = device.ticks;
   run(gb, 20);
   assert(ticks == device.ticks);
}

struct Cable : gambatte::SerialIO {
   unsigned sent, received;
   bool receiver;
   explicit Cable(bool receiver = false) : sent(0), received(0), receiver(receiver) {}
   bool check(Byte out, Byte &in, bool &fast) {
      if (!receiver)
         return false;
      assert(out == 0x20 + received && received < 16);
      in = static_cast<Byte>(0xA0 + received++);
      fast = false;
      return true;
   }
   Byte send(Byte out, bool fast) {
      assert(!fast && out == 0x20 + sent);
      return static_cast<Byte>(0xA0 + sent++);
   }
};

static void checkLegacy() {
   Rom rom; rom.program(sequence(0x20, 16), false, false, true);
   Cable cable;
   gambatte::GB gb;
   load(gb, rom, false);
   gb.setSerialIO(&cable);
   waitDone(gb);
   verify(gb, sequence(0xA0, 16));
   assert(cable.sent == 16);
   // With no attached device an internal-clock byte still receives 0xFF.
   gb.setSerialIO(0);
   gb.reset();
   waitDone(gb);
   verify(gb, std::vector<Byte>(16, 0xFF));
}

static void checkLegacyReceiver() {
   Rom rom; rom.program(sequence(0x20, 16), true, false, false);
   Cable cable(true);
   gambatte::GB gb;
   load(gb, rom, false);
   gb.setSerialIO(&cable);
   waitDone(gb);
   verify(gb, sequence(0xA0, 16));
   assert(cable.received == 16 && cable.sent == 0);
}

static void checkClockWithInternalTransfer() {
   Rom rom; rom.program(sequence(0x20, 16), false, false, true);
   Clock device;
   gambatte::GB gb;
   load(gb, rom, false);
   gb.setSerialIO(&device);
   waitDone(gb);
   verify(gb, std::vector<Byte>(16, 0xFF));
   assert(device.legacySends == 16 && device.armedTicks == 0);
   assert(device.unarmedTicks > 0 && device.timingOk);
}

// Exercise the real protocol model against an emulated port. A synthetic
// second player responds directly, without running a second emulator yet.
struct HubClock : gambatte::SerialIO {
   gambatte::Dmg07Hub hub;
   unsigned dataRound;
   HubClock() : dataRound(0) { hub.setPorts(3); }
   bool check(Byte, Byte &, bool &) { return false; }
   Byte send(Byte, bool) { return 0xFF; }
   bool hasExternalClock() const { return true; }
   unsigned long externalClockPeriod() const { return hub.nextDelayCycles(); }
   bool externalClockExchange(unsigned long, bool, Byte out, bool armed, Byte &in) {
      Byte replies[4] = {out, 0x88, 0, 0};
      if (hub.phase() == gambatte::Dmg07Hub::Data)
         replies[1] = static_cast<Byte>(0xB0 + (dataRound++ % 16));
      Byte output[4]; hub.output(output);
      in = output[0];
      hub.advance(replies, armed ? 3 : 2);
      return armed;
   }
};

static void checkHub() {
   const Byte request[] = {0x88, 0x88, 0x28, 4, 0xAA, 0xAA, 0xAA, 0xAA};
   std::vector<Byte> tx(request, request + sizeof request);
   tx.insert(tx.end(), 5, 0); // sync markers
   for (unsigned i = 0; i < 32; ++i)
      tx.push_back(static_cast<Byte>(0x30 + i));
   std::vector<Byte> rx;
   const Byte ping[] = {0xFE, 1, 0x31, 0x31, 0xFE, 0x31, 0x31, 0x31};
   rx.insert(rx.end(), ping, ping + sizeof ping);
   rx.insert(rx.end(), 5, 0xCC);
   rx.insert(rx.end(), 15, 0);
   // Final CC still samples handshake data. Payload begins on the next clock.
   for (unsigned i = 0; i < 4; ++i) rx.push_back(static_cast<Byte>(0x30 + i));
   for (unsigned i = 0; i < 4; ++i) rx.push_back(static_cast<Byte>(0xB0 + i));
   rx.insert(rx.end(), 8, 0);
   rx.push_back(0x40); // first byte of next full block
   Rom rom; rom.program(tx, true, false, false);
   HubClock adapter;
   gambatte::GB gb;
   load(gb, rom, false);
   gb.setSerialIO(&adapter);
   waitDone(gb);
   verify(gb, rx);
   assert(adapter.hub.phase() == gambatte::Dmg07Hub::Data);
   assert(adapter.hub.sessionPorts() == 3);
}

} // namespace

int main() {
   checkClock(false, false);
   puts("PASS: DMG polling, timing, save/load, detach");
   checkClock(true, false);
   puts("PASS: DMG HALT and serial IRQ");
   checkClock(true, true);
   puts("PASS: CGB double-speed clock and HALT");
   checkDetachDuringExchange();
   puts("PASS: detach during accessory callback");
   checkLegacy();
   puts("PASS: classic cable and disconnected internal clock");
   checkLegacyReceiver();
   puts("PASS: classic cable external-clock receiver");
   checkClockWithInternalTransfer();
   puts("PASS: accessory does not complete an internal-clock transfer");
   checkHub();
   puts("PASS: DMG-07 hub through the real emulated serial port");
   puts("DMG-07 external clock: all tests passed");
}
