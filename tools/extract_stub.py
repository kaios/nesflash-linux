#!/usr/bin/env python3
"""Copies the original loader stub out of nes_flash_20250304.exe.

    nesflash-extract-stub NES_FLASH.EXE [OUTPUT]

nesflash writes its own loader (loader/loader.s) to the cart and does not ship
the one from the Windows tool. If you own nes_flash_20250304.exe and want to
use its loader instead, this copies it out of your copy of the exe, checks
that it is the expected 4096 bytes, and saves it (by default to
~/.local/share/nesflash/original_stub.bin). Then run:

    nesflash --stub ~/.local/share/nesflash/original_stub.bin

or set NESFLASH_STUB to that path.
"""
import hashlib
import os
import sys

STUB_SIZE = 0x1000
KNOWN_OFFSET = 0x92F8E8   # in nes_flash_20250304.exe
STUB_SHA256 = '530ca5a9f1ff6681cee86b23d66e6c50bfcaacd937ba0b5270b67ba0ecee5521'
CODE_START = bytes.fromhex('78d8a2ff9a')   # sei / cld / ldx #$ff / txs at $F400


def find_stub(exe):
    candidates = [KNOWN_OFFSET]
    i = exe.find(CODE_START)
    while i >= 0:
        candidates.append(i - 0x400)
        i = exe.find(CODE_START, i + 1)
    for off in candidates:
        if 0 <= off <= len(exe) - STUB_SIZE:
            block = exe[off:off + STUB_SIZE]
            if hashlib.sha256(block).hexdigest() == STUB_SHA256:
                return off, block
    return None, None


def main():
    if len(sys.argv) not in (2, 3) or sys.argv[1] in ('-h', '--help'):
        sys.exit(__doc__.strip())
    out = sys.argv[2] if len(sys.argv) == 3 else os.path.join(
        os.environ.get('XDG_DATA_HOME') or os.path.expanduser('~/.local/share'), 'nesflash', 'original_stub.bin')
    with open(sys.argv[1], 'rb') as f:
        exe = f.read()
    off, stub = find_stub(exe)
    if stub is None:
        sys.exit('%s: the loader stub was not found (expected nes_flash_20250304.exe)' % sys.argv[1])
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    with open(out, 'wb') as f:
        f.write(stub)
    print('Saved the original loader stub (file offset 0x%x, SHA-256 %s...) to:' % (off, STUB_SHA256[:16]))
    print('  ' + out)
    print('Use it with:  nesflash --stub %s' % out)


if __name__ == '__main__':
    main()
