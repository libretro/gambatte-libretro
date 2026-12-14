#!/usr/bin/env python3
"""Writes a 32 KiB Game Boy test ROM for the link cable and infrared port.

The unit whose joypad first shows A clocks 16 bytes, 0x10 + n, leaving
--delay passes of a 7-cycle loop before each; the one showing B answers each
with 0x80 + n. Each keeps what it received at 0xC100 and the count at 0xC0F1.
Then the two flash at each other over infrared and set 0xC0F2 to 1. --fast
runs both in double speed with the Game Boy Color's fast serial clock.
"""
import argparse

p = argparse.ArgumentParser()
p.add_argument('out')
p.add_argument('--fast', action='store_true')
p.add_argument('--delay', type=lambda v: int(v, 0), default=0x200)
args = p.parse_args()

code = bytearray()
labels = {}
fixups = []
BASE = 0x150


def emit(*xs):
    code.extend(xs)


def label(name):
    labels[name] = BASE + len(code)


def jr(op, name):
    emit(op, 0)
    fixups.append(('jr', len(code) - 1, name))


def jp(name):
    emit(0xC3, 0, 0)
    fixups.append(('jp', len(code) - 2, name))


def ldh_imm(reg, value):        # ld a,value ; ldh (reg),a
    emit(0x3E, value, 0xE0, reg)


def store(addr):                # ld (addr),a
    emit(0xEA, addr & 0xFF, addr >> 8)


def wait_bit_clear(reg, mask, name):
    label(name)
    emit(0xF0, reg, 0xE6, mask)
    jr(0x20, name)


emit(0xF3, 0x31, 0xFF, 0xDF)    # di ; ld sp,$dfff
if args.fast:
    ldh_imm(0x4D, 0x01)         # KEY1: switch speed
    emit(0x10, 0x00)            # stop

label('button')
ldh_imm(0x00, 0x10)             # select the action buttons
emit(0xF0, 0x00, 0xF0, 0x00, 0xE6, 0x03, 0xFE, 0x03)
jr(0x28, 'button')
emit(0xE6, 0x01)
jr(0x28, 'master')
jp('slave')

label('master')
emit(0x3E, 1)
store(0xC0F0)
emit(0x21, 0x00, 0xC1, 0x1E, 0x00)          # ld hl,$c100 ; ld e,0
label('master_byte')
emit(0x01, args.delay & 0xFF, args.delay >> 8)
label('delay')
emit(0x0B, 0x78, 0xB1)                      # dec bc ; ld a,b ; or c
jr(0x20, 'delay')
emit(0x7B, 0xC6, 0x10, 0xE0, 0x01)          # SB = 0x10 + e
ldh_imm(0x02, 0x83 if args.fast else 0x81)
wait_bit_clear(0x02, 0x80, 'master_wait')
emit(0xF0, 0x01, 0x22, 0x1C, 0x7B, 0xFE, 16)
jr(0x20, 'master_byte')
emit(0x7B)
store(0xC0F1)
jp('infrared')

label('slave')
emit(0x3E, 2)
store(0xC0F0)
emit(0x21, 0x00, 0xC1, 0x1E, 0x00)
label('slave_byte')
emit(0x7B, 0xC6, 0x80, 0xE0, 0x01)          # SB = 0x80 + e
ldh_imm(0x02, 0x80)
wait_bit_clear(0x02, 0x80, 'slave_wait')
emit(0xF0, 0x01, 0x22, 0x1C, 0x7B, 0xFE, 16)
jr(0x20, 'slave_byte')
emit(0x7B)
store(0xC0F1)
jp('infrared')

# The master lights first; the slave answers once it sees light.
label('infrared')
emit(0xFA, 0xF0, 0xC0, 0xFE, 1)
jr(0x20, 'infrared_slave')
ldh_imm(0x56, 0xC1)
wait_bit_clear(0x56, 0x02, 'infrared_master_wait')
emit(0x3E, 1)
store(0xC0F2)
ldh_imm(0x56, 0xC0)
jp('done')
label('infrared_slave')
ldh_imm(0x56, 0xC0)
wait_bit_clear(0x56, 0x02, 'infrared_slave_wait')
emit(0x3E, 1)
store(0xC0F2)
ldh_imm(0x56, 0xC1)
label('done')
jr(0x18, 'done')

for kind, at, name in fixups:
    target = labels[name]
    if kind == 'jr':
        rel = target - (BASE + at + 1)
        assert -128 <= rel < 128, name
        code[at] = rel & 0xFF
    else:
        code[at] = target & 0xFF
        code[at + 1] = target >> 8

rom = bytearray(0x8000)
rom[0x100:0x104] = bytes([0x00, 0xC3, BASE & 0xFF, BASE >> 8])
rom[0x134:0x13C] = b'LINKTEST'
rom[0x143] = 0x80               # Game Boy Color enhanced
rom[BASE:BASE + len(code)] = code
rom[0x14D] = (-sum(rom[0x134:0x14D]) - 25) & 0xFF
with open(args.out, 'wb') as f:
    f.write(rom)
