#!/usr/bin/env python3
"""Software stand-in for the USB 0483:5751 NES programmer, for testing only.

Creates a pseudo-terminal, prints its path, and answers the 64-byte command
protocol the way nes_flash_20250304.exe expects. The cartridge model is a
simplification built from what the Windows tool does (it is NOT a hardware
reference):

  * linear flash, mapped as 32 KiB windows at $8000 selected by writes to
    $8001 (value = offset >> 15)
  * the loader stub area at $F000 is visible when $5100 is 0xE0 or 0xFE
  * AMD command set: autoselect (0x90), CFI (0x98), chip erase (0x80/0x10)
  * 8 KiB SRAM at $6000-$7FFF

Usage: mock_programmer.py [--flash-size BYTES]
"""
import argparse
import os
import pty
import sys
import termios
import tty

FLASH_ID = bytes([0x01, 0x00, 0x7E, 0x00])


class Cart:
    def __init__(self, flash_size):
        self.flash = bytearray(os.urandom(flash_size))   # unknown contents
        self.stub = bytearray(b"\xff" * 0x1000)          # blank: no "852"
        self.sram = bytearray(os.urandom(0x2000))
        self.regs = {}
        self.bank = 0
        self.mode = "read"      # read | autoselect | cfi
        self.unlock = []        # recent (addr, value) command writes
        self.erase_polls = 0

    def stub_visible(self):
        return self.regs.get(0x5100) in (0xE0, 0xFE)

    def flash_off(self, addr):
        return (self.bank * 0x8000 + (addr - 0x8000)) % len(self.flash)

    def read(self, addr):
        if 0x6000 <= addr < 0x8000:
            return self.sram[addr - 0x6000]
        if addr < 0x8000:
            return 0
        if self.mode == "autoselect":
            return FLASH_ID[(addr - 0x8000) % 4]
        if self.mode == "cfi":
            cfi = bytearray(0x80)
            cfi[0x20], cfi[0x22], cfi[0x24] = ord("Q"), ord("R"), ord("Y")
            cfi[0x4E] = 0x14  # 2^20 bytes
            return cfi[(addr - 0x8000) % 0x80]
        if self.erase_polls > 0:  # still erasing: DQ7 data polling
            return 0x00
        if addr >= 0xF000 and self.stub_visible():
            return self.stub[addr - 0xF000]
        return self.flash[self.flash_off(addr)]

    def command(self, addr, value):
        """Bus write that the flash chip may interpret as a command."""
        if 0x5000 <= addr < 0x6000:
            self.regs[addr & 0xFF00] = value
            return
        if 0x6000 <= addr < 0x8000:
            self.sram[addr - 0x6000] = value
            return
        if addr == 0x8001:
            self.bank = value
            return
        if value == 0xF0:
            self.mode, self.unlock = "read", []
            return
        if addr == 0x8AAA and value == 0x98:
            self.mode, self.unlock = "cfi", []
            return
        self.unlock.append((addr, value))
        seq = self.unlock[-6:]
        if seq == [(0x8AAA, 0xAA), (0x8555, 0x55), (0x8AAA, 0x80),
                   (0x8AAA, 0xAA), (0x8555, 0x55), (0x8AAA, 0x10)]:
            self.flash[:] = b"\xff" * len(self.flash)
            self.stub[:] = b"\xff" * len(self.stub)
            self.erase_polls = 2
            self.unlock = []
        elif self.unlock[-3:] == [(0x8AAA, 0xAA), (0x8555, 0x55), (0x8AAA, 0x90)]:
            self.mode, self.unlock = "autoselect", []

    def program(self, addr, data):
        for i, b in enumerate(data):
            a = addr + i
            if a >= 0xF000 and self.stub_visible():
                self.stub[a - 0xF000] &= b
            else:
                off = self.flash_off(a)
                self.flash[off] &= b


def serve(fd, cart):
    buf = b""
    while True:
        try:
            chunk = os.read(fd, 4096)
        except OSError:
            return
        if not chunk:
            return
        buf += chunk
        while len(buf) >= 64:
            pkt, buf = buf[:64], buf[64:]
            if pkt[0] != 0x55:
                print(f"mock: bad magic {pkt[:8].hex()}", file=sys.stderr)
                continue
            cmd = pkt[1]
            addr = pkt[2] | pkt[3] << 8
            ln = pkt[4] | pkt[5] << 8
            data = pkt[6:6 + ln]
            if cmd == 0x81:
                reply = bytearray(64)
                reply[0] = 0xAA
                reply[1:1 + 12] = b"NES-MOCK-V1\x00"
                os.write(fd, bytes(reply))
            elif cmd == 0x80:
                cart.mode = "read"
                os.write(fd, b"\x00" * 4)
            elif cmd == 0x00:
                if addr == 0x8000 and ln == 4 and cart.erase_polls > 0:
                    cart.erase_polls -= 1
                    os.write(fd, b"\x00" * 4)
                    continue
                os.write(fd, bytes(cart.read(addr + i) for i in range(ln)))
            elif cmd == 0x02:
                for i, b in enumerate(data):
                    cart.command(addr + i, b)
                os.write(fd, b"\x00" * 4)
            elif cmd == 0x04:
                if ln == 1:
                    cart.command(addr, data[0])
                else:
                    cart.program(addr, data)
                os.write(fd, b"\x00" * 4)
            elif cmd == 0x03:
                os.write(fd, b"\x00" * 4)
            else:
                print(f"mock: unknown command {cmd:#x}", file=sys.stderr)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--flash-size", type=int, default=1 << 20)
    args = ap.parse_args()
    master, slave = pty.openpty()
    tty.setraw(slave)
    attrs = termios.tcgetattr(slave)
    attrs[3] &= ~termios.ECHO
    termios.tcsetattr(slave, termios.TCSANOW, attrs)
    print(os.ttyname(slave), flush=True)
    serve(master, Cart(args.flash_size))


if __name__ == "__main__":
    main()
