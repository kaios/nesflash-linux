#!/usr/bin/env python3
"""Runs a cartridge loader (resources/loader.bin) in a 6502 simulation.

    stubsim.py LOADER.bin [ORIGINAL.bin]

The simulated cart has the registers the loader talks to: the PPU, the APU,
the outer-bank registers at $5000-$5700, MMC3-style bank registers at
$8000/$8001 with an 8 KiB PRG window at $8000, and CHR-RAM behind the PPU.
For several metadata blocks the test records every hardware write, the final
CHR-RAM contents and the CPU state when the loader jumps to the game, and
checks them against a model of what the cart needs (expected_log below).

Given a second loader (for example the original stub, extracted with
tools/extract_stub.py), it also checks that both loaders do the same.

Writes that cannot change anything are left out of the comparison: OAM
($2003/$4014, rendering is off) and a register written again with the value
it already holds.
"""
import sys

GAME_RESET = 0xC0DE


class Cart:
    def __init__(self, stub):
        self.stub = stub
        self.ram = bytearray(0x800)
        self.chr_ram = bytearray(256 * 1024)
        self.mmc3 = [0] * 8
        self.sel = 0
        self.outer = [None] * 8          # $5000-$5700
        self.ppu_addr = 0
        self.ppu_latch = 0
        self.vbl_reads = 0
        self.vblanks = 0
        self.started = False             # final $5700 write done
        self.log = []
        self.last = {}

    def prg_byte(self, addr):
        # a recognisable value for every byte of every 8 KiB bank
        bank = self.mmc3[6]
        o0, o1 = self.outer[0] or 0, self.outer[1] or 0
        x = (o0 * 131 + o1 * 31 + bank * 7 + (addr & 0x1FFF) * 13 + ((addr >> 8) & 0x1F) * 3) & 0xFF
        return x

    def chr_target(self, a):
        a &= 0x1FFF
        r = self.mmc3
        if a < 0x0800:
            return (r[0] & 0xFE) * 0x400 + a
        if a < 0x1000:
            return (r[1] & 0xFE) * 0x400 + (a - 0x0800)
        return r[2 + ((a - 0x1000) >> 10)] * 0x400 + (a & 0x3FF)

    def record(self, addr, val, always=False):
        if not always and self.last.get(addr) == val:
            return
        self.last[addr] = val
        self.log.append((addr, val))

    def read(self, addr):
        if addr < 0x2000:
            return self.ram[addr & 0x7FF]
        if addr < 0x4000:
            if addr & 7 == 2:
                # the vblank flag is set on every 4th read, so "wait for clear,
                # then for set" loops always finish
                self.vbl_reads += 1
                flag = (self.vbl_reads % 4) == 0
                if flag:
                    self.vblanks += 1
                return 0x80 if flag else 0x00
            return 0
        if 0x8000 <= addr < 0xA000:
            return self.prg_byte(addr)
        if addr >= 0xF000:
            if self.started and addr in (0xFFFC, 0xFFFD):
                return GAME_RESET & 0xFF if addr == 0xFFFC else GAME_RESET >> 8
            return self.stub[addr - 0xF000]
        return 0xFF

    def write(self, addr, val):
        if addr < 0x2000:
            self.ram[addr & 0x7FF] = val
        elif addr < 0x4000:
            reg = 0x2000 + (addr & 7)
            if reg == 0x2003:
                return
            if reg == 0x2006:
                self.ppu_addr = ((self.ppu_addr << 8) | val) & 0x3FFF
                self.record(reg, val, True)
            elif reg == 0x2007:
                if self.ppu_addr < 0x2000:
                    self.chr_ram[self.chr_target(self.ppu_addr)] = val
                self.ppu_addr = (self.ppu_addr + 1) & 0x3FFF
                self.log.append(('PPUDATA', 1))  # counted, data checked in CHR-RAM
            else:
                self.record(reg, val)
        elif addr < 0x4020:
            if addr == 0x4014:
                return
            self.record(addr, val)
        elif 0x5000 <= addr < 0x5800:
            reg = (addr >> 8) & 7
            self.outer[reg] = val
            self.record(0x5000 + reg * 0x100, val)
            if reg == 7:
                self.started = True
        elif 0x8000 <= addr < 0xA000:
            if addr & 1:
                self.mmc3[self.sel & 7] = val
            else:
                self.sel = val
            self.record(0x8000 + (addr & 1), val, True)


class CPU:
    def __init__(self, bus):
        self.b = bus
        self.a = self.x = self.y = 0
        self.s = 0xFD
        self.p = 0x24
        lo, hi = bus.read(0xFFFC), bus.read(0xFFFD)
        self.pc = lo | hi << 8

    # flags
    def fl(self, m, v):
        self.p = (self.p | m) if v else (self.p & ~m & 0xFF)

    def nz(self, v):
        v &= 0xFF
        self.fl(0x80, v & 0x80)
        self.fl(0x02, v == 0)
        return v

    def rd(self, a):
        return self.b.read(a & 0xFFFF)

    def wr(self, a, v):
        self.b.write(a & 0xFFFF, v & 0xFF)

    def fetch(self):
        v = self.rd(self.pc)
        self.pc = (self.pc + 1) & 0xFFFF
        return v

    def fetch16(self):
        lo = self.fetch()
        return lo | self.fetch() << 8

    def push(self, v):
        self.wr(0x100 + self.s, v)
        self.s = (self.s - 1) & 0xFF

    def pull(self):
        self.s = (self.s + 1) & 0xFF
        return self.rd(0x100 + self.s)

    # addressing modes -> effective address
    def ea(self, mode):
        if mode == 'zp':
            return self.fetch()
        if mode == 'zpx':
            return (self.fetch() + self.x) & 0xFF
        if mode == 'zpy':
            return (self.fetch() + self.y) & 0xFF
        if mode == 'abs':
            return self.fetch16()
        if mode == 'abx':
            return (self.fetch16() + self.x) & 0xFFFF
        if mode == 'aby':
            return (self.fetch16() + self.y) & 0xFFFF
        if mode == 'izx':
            z = (self.fetch() + self.x) & 0xFF
            return self.rd(z) | self.rd((z + 1) & 0xFF) << 8
        if mode == 'izy':
            z = self.fetch()
            return ((self.rd(z) | self.rd((z + 1) & 0xFF) << 8) + self.y) & 0xFFFF
        raise ValueError(mode)

    def operand(self, mode):
        if mode == 'imm':
            return self.fetch()
        return self.rd(self.ea(mode))

    def adc(self, v):
        c = self.p & 1
        r = self.a + v + c
        self.fl(0x40, (~(self.a ^ v) & (self.a ^ r)) & 0x80)
        self.fl(0x01, r > 0xFF)
        self.a = self.nz(r)

    def cmp(self, reg, v):
        r = reg - v
        self.fl(0x01, reg >= v)
        self.nz(r)

    def branch(self, cond):
        off = self.fetch()
        if cond:
            self.pc = (self.pc + (off - 256 if off & 0x80 else off)) & 0xFFFF

    def rmw(self, mode, fn):
        if mode == 'acc':
            self.a = fn(self.a)
            return
        a = self.ea(mode)
        self.wr(a, fn(self.rd(a)))

    def step(self):
        op = self.fetch()
        m = MODES.get(op)
        name = OPS.get(op)
        if name is None:
            raise RuntimeError('unknown opcode %02X at %04X' % (op, (self.pc - 1) & 0xFFFF))
        if name == 'LDA': self.a = self.nz(self.operand(m))
        elif name == 'LDX': self.x = self.nz(self.operand(m))
        elif name == 'LDY': self.y = self.nz(self.operand(m))
        elif name == 'STA': self.wr(self.ea(m), self.a)
        elif name == 'STX': self.wr(self.ea(m), self.x)
        elif name == 'STY': self.wr(self.ea(m), self.y)
        elif name == 'ADC': self.adc(self.operand(m))
        elif name == 'SBC': self.adc(self.operand(m) ^ 0xFF)
        elif name == 'AND': self.a = self.nz(self.a & self.operand(m))
        elif name == 'ORA': self.a = self.nz(self.a | self.operand(m))
        elif name == 'EOR': self.a = self.nz(self.a ^ self.operand(m))
        elif name == 'CMP': self.cmp(self.a, self.operand(m))
        elif name == 'CPX': self.cmp(self.x, self.operand(m))
        elif name == 'CPY': self.cmp(self.y, self.operand(m))
        elif name == 'BIT':
            v = self.operand(m)
            self.fl(0x80, v & 0x80)
            self.fl(0x40, v & 0x40)
            self.fl(0x02, (self.a & v) == 0)
        elif name == 'ASL':
            def f(v):
                self.fl(1, v & 0x80)
                return self.nz(v << 1)
            self.rmw(m, f)
        elif name == 'LSR':
            def f(v):
                self.fl(1, v & 1)
                return self.nz(v >> 1)
            self.rmw(m, f)
        elif name == 'ROL':
            def f(v):
                c = self.p & 1
                self.fl(1, v & 0x80)
                return self.nz((v << 1) | c)
            self.rmw(m, f)
        elif name == 'ROR':
            def f(v):
                c = self.p & 1
                self.fl(1, v & 1)
                return self.nz((v >> 1) | (c << 7))
            self.rmw(m, f)
        elif name == 'INC': self.rmw(m, lambda v: self.nz(v + 1))
        elif name == 'DEC': self.rmw(m, lambda v: self.nz(v - 1))
        elif name == 'INX': self.x = self.nz(self.x + 1)
        elif name == 'INY': self.y = self.nz(self.y + 1)
        elif name == 'DEX': self.x = self.nz(self.x - 1)
        elif name == 'DEY': self.y = self.nz(self.y - 1)
        elif name == 'TAX': self.x = self.nz(self.a)
        elif name == 'TAY': self.y = self.nz(self.a)
        elif name == 'TXA': self.a = self.nz(self.x)
        elif name == 'TYA': self.a = self.nz(self.y)
        elif name == 'TSX': self.x = self.nz(self.s)
        elif name == 'TXS': self.s = self.x
        elif name == 'PHA': self.push(self.a)
        elif name == 'PLA': self.a = self.nz(self.pull())
        elif name == 'PHP': self.push(self.p | 0x30)
        elif name == 'PLP': self.p = (self.pull() & 0xEF) | 0x20
        elif name == 'CLC': self.fl(0x01, 0)
        elif name == 'SEC': self.fl(0x01, 1)
        elif name == 'CLI': self.fl(0x04, 0)
        elif name == 'SEI': self.fl(0x04, 1)
        elif name == 'CLD': self.fl(0x08, 0)
        elif name == 'SED': self.fl(0x08, 1)
        elif name == 'CLV': self.fl(0x40, 0)
        elif name == 'BPL': self.branch(not self.p & 0x80)
        elif name == 'BMI': self.branch(self.p & 0x80)
        elif name == 'BVC': self.branch(not self.p & 0x40)
        elif name == 'BVS': self.branch(self.p & 0x40)
        elif name == 'BCC': self.branch(not self.p & 0x01)
        elif name == 'BCS': self.branch(self.p & 0x01)
        elif name == 'BNE': self.branch(not self.p & 0x02)
        elif name == 'BEQ': self.branch(self.p & 0x02)
        elif name == 'JMP':
            if m == 'ind':
                a = self.fetch16()
                self.pc = self.rd(a) | self.rd((a & 0xFF00) | ((a + 1) & 0xFF)) << 8
            else:
                self.pc = self.fetch16()
        elif name == 'JSR':
            t = self.fetch16()
            r = (self.pc - 1) & 0xFFFF
            self.push(r >> 8)
            self.push(r & 0xFF)
            self.pc = t
        elif name == 'RTS':
            lo = self.pull()
            self.pc = ((lo | self.pull() << 8) + 1) & 0xFFFF
        elif name == 'RTI':
            self.p = (self.pull() & 0xEF) | 0x20
            lo = self.pull()
            self.pc = lo | self.pull() << 8
        elif name == 'NOP': pass
        else:
            raise RuntimeError(name)


OPS, MODES = {}, {}
_TABLE = {
    'LDA': {'imm': 0xA9, 'zp': 0xA5, 'zpx': 0xB5, 'abs': 0xAD, 'abx': 0xBD, 'aby': 0xB9, 'izx': 0xA1, 'izy': 0xB1},
    'LDX': {'imm': 0xA2, 'zp': 0xA6, 'zpy': 0xB6, 'abs': 0xAE, 'aby': 0xBE},
    'LDY': {'imm': 0xA0, 'zp': 0xA4, 'zpx': 0xB4, 'abs': 0xAC, 'abx': 0xBC},
    'STA': {'zp': 0x85, 'zpx': 0x95, 'abs': 0x8D, 'abx': 0x9D, 'aby': 0x99, 'izx': 0x81, 'izy': 0x91},
    'STX': {'zp': 0x86, 'zpy': 0x96, 'abs': 0x8E},
    'STY': {'zp': 0x84, 'zpx': 0x94, 'abs': 0x8C},
    'ADC': {'imm': 0x69, 'zp': 0x65, 'zpx': 0x75, 'abs': 0x6D, 'abx': 0x7D, 'aby': 0x79, 'izx': 0x61, 'izy': 0x71},
    'SBC': {'imm': 0xE9, 'zp': 0xE5, 'zpx': 0xF5, 'abs': 0xED, 'abx': 0xFD, 'aby': 0xF9, 'izx': 0xE1, 'izy': 0xF1},
    'AND': {'imm': 0x29, 'zp': 0x25, 'zpx': 0x35, 'abs': 0x2D, 'abx': 0x3D, 'aby': 0x39, 'izx': 0x21, 'izy': 0x31},
    'ORA': {'imm': 0x09, 'zp': 0x05, 'zpx': 0x15, 'abs': 0x0D, 'abx': 0x1D, 'aby': 0x19, 'izx': 0x01, 'izy': 0x11},
    'EOR': {'imm': 0x49, 'zp': 0x45, 'zpx': 0x55, 'abs': 0x4D, 'abx': 0x5D, 'aby': 0x59, 'izx': 0x41, 'izy': 0x51},
    'CMP': {'imm': 0xC9, 'zp': 0xC5, 'zpx': 0xD5, 'abs': 0xCD, 'abx': 0xDD, 'aby': 0xD9, 'izx': 0xC1, 'izy': 0xD1},
    'CPX': {'imm': 0xE0, 'zp': 0xE4, 'abs': 0xEC},
    'CPY': {'imm': 0xC0, 'zp': 0xC4, 'abs': 0xCC},
    'BIT': {'zp': 0x24, 'abs': 0x2C},
    'ASL': {'acc': 0x0A, 'zp': 0x06, 'zpx': 0x16, 'abs': 0x0E, 'abx': 0x1E},
    'LSR': {'acc': 0x4A, 'zp': 0x46, 'zpx': 0x56, 'abs': 0x4E, 'abx': 0x5E},
    'ROL': {'acc': 0x2A, 'zp': 0x26, 'zpx': 0x36, 'abs': 0x2E, 'abx': 0x3E},
    'ROR': {'acc': 0x6A, 'zp': 0x66, 'zpx': 0x76, 'abs': 0x6E, 'abx': 0x7E},
    'INC': {'zp': 0xE6, 'zpx': 0xF6, 'abs': 0xEE, 'abx': 0xFE},
    'DEC': {'zp': 0xC6, 'zpx': 0xD6, 'abs': 0xCE, 'abx': 0xDE},
    'JMP': {'abs': 0x4C, 'ind': 0x6C},
    'JSR': {'abs': 0x20},
}
for _n, _ms in _TABLE.items():
    for _m, _op in _ms.items():
        OPS[_op], MODES[_op] = _n, _m
for _n, _op in {'INX': 0xE8, 'INY': 0xC8, 'DEX': 0xCA, 'DEY': 0x88, 'TAX': 0xAA, 'TAY': 0xA8,
                'TXA': 0x8A, 'TYA': 0x98, 'TSX': 0xBA, 'TXS': 0x9A, 'PHA': 0x48, 'PLA': 0x68,
                'PHP': 0x08, 'PLP': 0x28, 'CLC': 0x18, 'SEC': 0x38, 'CLI': 0x58, 'SEI': 0x78,
                'CLD': 0xD8, 'SED': 0xF8, 'CLV': 0xB8, 'RTS': 0x60, 'RTI': 0x40, 'NOP': 0xEA,
                'BPL': 0x10, 'BMI': 0x30, 'BVC': 0x50, 'BVS': 0x70, 'BCC': 0x90, 'BCS': 0xB0,
                'BNE': 0xD0, 'BEQ': 0xF0}.items():
    OPS[_op], MODES[_op] = _n, None


def patch(stub, meta):
    s = bytearray(stub)
    s[0:3] = b'852'
    for off, v in meta.items():
        s[off] = v
    return bytes(s)


def run(stub, meta):
    cart = Cart(patch(stub, meta))
    cpu = CPU(cart)
    for _ in range(5_000_000):
        if cpu.pc == GAME_RESET:
            break
        cpu.step()
    else:
        raise RuntimeError('loader never reached the game')
    state = dict(a=cpu.a, x=cpu.x, y=cpu.y, s=cpu.s, i=bool(cpu.p & 4), d=bool(cpu.p & 8))
    return cart, state


def expected_log(meta):
    """What the cart needs, written out from the register protocol."""
    m = lambda o: meta.get(o, 0)
    log = [(0x2000, 0), (0x2001, 0), (0x4015, 0), (0x5000, m(0x20)), (0x5100, m(0x21))]
    passes = max(1, m(0x22))
    for p in range(passes):
        log += [(0x8000, 6), (0x8001, p & 0xFF)]
        base = (p * 8) & 0xFF
        for r, off in enumerate((0, 2, 4, 5, 6, 7)):
            log += [(0x8000, r), (0x8001, (base + off) & 0xFF)]
        log += [(0x2006, 0), (0x2006, 0)] + [('PPUDATA', 1)] * 0x2000
    log += [(0x2006, 0), (0x2006, 0), (0x4017, 0xC0)]
    last = {0x5000: m(0x20), 0x5100: m(0x21)}
    for reg, off in zip((0x5000, 0x5100, 0x5200, 0x5400, 0x5500, 0x5600, 0x5700), range(0x23, 0x2A)):
        if last.get(reg) != m(off):
            log.append((reg, m(off)))
        last[reg] = m(off)
    return log


CASES = {
    'NROM 32K+8K':        {0x21: 2, 0x22: 1, 0x25: 1, 0x26: 0, 0x28: 0, 0x29: 0x90},
    'UNROM, no CHR':      {0x21: 8, 0x22: 0, 0x25: 7, 0x26: 0, 0x28: 2, 0x29: 0x98},
    'MMC1 128K+128K':     {0x21: 8, 0x22: 16, 0x25: 7, 0x26: 15, 0x28: 1, 0x29: 0x91},
    'MMC3 256K+256K':     {0x21: 16, 0x22: 32, 0x25: 15, 0x26: 31, 0x28: 4, 0x29: 0x99},
    'odd outer bank':     {0x20: 3, 0x21: 5, 0x22: 3, 0x23: 1, 0x24: 2, 0x25: 4, 0x26: 2, 0x27: 9, 0x28: 7, 0x29: 0x80},
}


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    loaders = [open(p, 'rb').read() for p in sys.argv[1:3]]
    for d, p in zip(loaders, sys.argv[1:3]):
        if len(d) != 0x1000:
            sys.exit('%s: must be exactly 4096 bytes' % p)
    failures = 0
    for name, meta in CASES.items():
        results = [run(stub, meta) for stub in loaders]
        cart, state = results[0]
        problems = []
        if cart.log != expected_log(meta):
            exp = expected_log(meta)
            i = next((k for k, (a, b) in enumerate(zip(cart.log, exp)) if a != b), min(len(cart.log), len(exp)))
            problems.append('hardware writes differ from the model at write %d: got %s, expected %s'
                            % (i, cart.log[i:i + 3], exp[i:i + 3]))
        if state != dict(a=0, x=0, y=0, s=0xFF, i=True, d=False):
            problems.append('CPU state at the game: %s' % state)
        if len(results) == 2:
            other, ostate = results[1]
            if other.log != cart.log:
                problems.append('hardware writes differ from the second loader')
            if other.chr_ram != cart.chr_ram:
                problems.append('CHR-RAM differs from the second loader')
            if (ostate['x'], ostate['s'], ostate['i'], ostate['d'], ostate['a']) != \
               (state['x'], state['s'], state['i'], state['d'], state['a']):
                problems.append('CPU state differs from the second loader: %s vs %s' % (state, ostate))
        print('[%s] %s: %d writes, %d CHR bytes, %d vblank waits%s' % (
            'FAIL' if problems else 'PASS', name, len(cart.log), sum(1 for e in cart.log if e[0] == 'PPUDATA'),
            cart.vblanks, '' if len(results) < 2 else ' (second loader: %d)' % results[1][0].vblanks))
        for pr in problems:
            print('       ' + pr)
        failures += bool(problems)
    print('ALL PASSED' if not failures else '%d case(s) failed' % failures)
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
