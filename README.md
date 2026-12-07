# nesflash: Linux port of `nes_flash_20250304.exe`

This is a native Qt 5 rewrite of the Windows tool "Flashkit Series Client V2.0"
(`nes_flash_20250304.exe`) for the STM32-based NES flash-cart programmer
(USB `0483:5751`). I reverse engineered the original with Ghidra 12.2. It
targets Debian 12 (bookworm) and also builds on newer Debian releases.

It does the same five things as the original:

| Button     | What it does                                                         |
|------------|----------------------------------------------------------------------|
| Read ROM   | Dumps the game on the cart to a `.nes` file                          |
| Write ROM  | Erases the cart and writes a `.nes` file (mappers 0, 1, 2, 3, 4, 7)  |
| Read RAM   | Saves the 8 KiB battery save to `.sav`/`.srm`                        |
| Write RAM  | Restores an 8 KiB save, then reads it back and checks the CRC32      |
| Cart info  | Shows the title, mapper, PRG and CHR size stored on the cart         |

## Install (Debian 12)

```sh
sudo apt install ./nesflash_2.0.20250304-1_amd64.deb
```

Then plug in the programmer and start **NES Flash** from the menu, or run
`nesflash`. The package includes a udev rule
(`/usr/lib/udev/rules.d/70-nesflash.rules`) that:
* gives the logged-in user access to the programmer's `/dev/ttyACM*` port,
* creates the `/dev/nesflash` symlink, and
* tells ModemManager to leave the device alone.

If the programmer was plugged in before you installed the package, unplug it
and plug it back in.

To use a specific port: `nesflash --port /dev/ttyACM1` (or set `NESFLASH_PORT`).

### The cartridge loader

Every flashed game needs a small 6502 boot loader at `$F000` on the cart.
nesflash writes its own (`loader/loader.s`) and does not include any code or
data from the Windows tool. If you own `nes_flash_20250304.exe` and would
rather use the loader that comes with it, copy it out of your copy of the exe
and point nesflash at it:

```sh
nesflash-extract-stub nes_flash_20250304.exe     # saves ~/.local/share/nesflash/original_stub.bin
nesflash --stub ~/.local/share/nesflash/original_stub.bin
```

(`NESFLASH_STUB=<file>` does the same as `--stub`.) The extractor checks the
SHA-256 of the 4096 bytes it copies, so it only accepts the expected stub.

## Build from source

On Debian 12:

```sh
sudo apt install build-essential debhelper qtbase5-dev qtbase5-dev-tools qt5-qmake
dpkg-buildpackage -us -uc -b          # makes ../nesflash_*.deb
# or, without packaging:
qmake nesflash.pro && make && ./nesflash
```

## Rebuilding the loader

`resources/loader.bin` is assembled from `loader/loader.s` and committed, so
building nesflash does not need an assembler. After changing the loader:

```sh
sudo apt install cc65
make -C loader          # rebuilds resources/loader.bin
make -C loader check    # runs tests/stubsim.py on it
```

## Testing without hardware

`tests/stubsim.py` runs the loader in a 6502 simulation of the cart (PPU,
APU, the `$5000-$5700` outer-bank registers, the MMC3-style `$8000/$8001`
registers and CHR-RAM). For several kinds of ROM it checks every hardware
write, the CHR-RAM contents and the CPU state when the game starts against a
model of what the cart needs. Give it a second loader and it also checks that
both behave the same:

```sh
python3 tests/stubsim.py resources/loader.bin
python3 tests/stubsim.py resources/loader.bin ~/.local/share/nesflash/original_stub.bin
```

nesflash's loader passes both checks: it makes the same hardware writes as the
original stub, in the same order, and waits the same number of frames. It has
only been checked in simulation; it has not yet been tried on a real cart. If
a game flashed with it does not start, flash it again with `--stub` and the
original loader, and please report it.


`tools/mock_programmer.py` is a software stand-in for the programmer and cart,
running on a pseudo-terminal. `tests/coretest.cpp` runs every operation against
it: flash, info, dump and compare, save write/read, and error cases.

```sh
cd tests && qmake && make
python3 ../tools/mock_programmer.py &      # prints e.g. /dev/pts/3
./coretest /dev/pts/3 /tmp/nesflash-test
```

The mock models what the Windows tool *expects*. It is not a model of the real
hardware, so treat a pass as "the host logic is consistent", not "proven on a
real cart".

## What the original does (reverse-engineering notes)

* **Transport.** The exe statically links hidapi, but it never uses it. It
  finds the programmer as a USB CDC-ACM COM port by matching the hardware ID
  `USB\VID_0483&PID_5751` (`0x405ca0`). On Linux that port is `/dev/ttyACMn`.
* **Packets.** Every command is a 64-byte packet:
  `55 cmd addrLo addrHi lenLo lenHi data[58]`.

  | cmd  | meaning                         | reply             |
  |------|---------------------------------|-------------------|
  | `00` | CPU-bus read (at most 0x2000)   | `len` raw bytes   |
  | `02` | CPU-bus write (at most 58 B)    | 4-byte ack        |
  | `03` | Set flash unlock addresses      | 4-byte ack        |
  | `04` | Flash write/program (at most 58 B) | 4-byte ack     |
  | `80` | Reset                           | 4-byte ack        |
  | `81` | Identify                        | 64 B: `AA "NES…"` |
* **Cart.** It is a CHR-RAM multicart with mapper registers at `$5000-$5700`.
  The flash is accessed through 32 KiB windows at `$8000`: window =
  `$8001 ← offset>>15`, and every 512 KiB the outer bank is set through
  `$5000/$5100`. Erase is a standard AMD chip erase (`AAA/555` unlock), polled
  every second until the flash reads `FF FF FF FF`.
* **Loader stub.** After the game data, a 4 KiB 6502 loader is written at
  `$F000` (the original's is at file offset `0x92f8e8` in the exe). Its first
  bytes hold the `"852"` signature, the title (the file name), PRG/CHR sizes,
  mapper and flags. See `src/nesrom.h` for the layout. Cart info and Read ROM
  read this block back. At power-on the loader copies the CHR data into
  CHR-RAM 8 KiB at a time, then writes the game's settings to `$5000-$5700`
  and jumps to the game's reset vector. nesflash's own loader in
  `loader/loader.s` does the same (see above).
* **Save RAM.** Enabled with `$5700←1, $5500←0`, then 8 KiB at `$6000`.

## Deliberate differences from the original

* **Read ROM writes the correct mirroring bit.** The original sets the dumped
  header's mirroring bit to `(flags>>3)&1`, which inverts it compared with how
  it was stored when flashing. As a result, NROM, UNROM and CNROM dumps had the
  wrong mirroring.
* **ROMs over 768 KiB are rejected.** The original silently cut them off at
  that size.
* **Erase gives up after 300 s.** The original would wait forever.
* **Device errors and timeouts are reported.** The original ignored them.
* **Write acks go into a scratch buffer.** The original read each 4-byte write
  ack into the caller's data buffer, overwriting 4 data bytes.
* **All operations run in a background thread.** In the original, Cart info
  and the save operations blocked the GUI.

## What is in this repository

Everything here was written for nesflash and is in the public domain. No
code, data or images from `nes_flash_20250304.exe` are included:

* the loader is `loader/loader.s`, assembled into `resources/loader.bin`;
* the icon is `data/nesflash.svg` (with `data/nesflash.png` rendered from it);
* `tools/extract_stub.py` only reads the original loader from a copy of the
  exe that you supply, on your own machine.
