// iNES handling and the cartridge loader stub. The flash layout and the
// metadata block were reverse engineered from nes_flash_20250304.exe
// (functions at 0x405010 and 0x4047d0); the loader itself is nesflash's own.
//
// The cartridge is a CHR-RAM multicart. The whole .nes payload (PRG followed by
// CHR) is written linearly into flash, and a 4 KiB 6502 loader stub is written
// at CPU $F000 of the last bank. At boot the stub copies CHR into CHR-RAM,
// programs the cart's mapper registers ($5000-$5700) from the metadata block
// below and jumps to the game's reset vector.
//
// Metadata block at the start of the stub ($F000):
//   +0x00  "852"          signature (checked by Cart info / Read ROM)
//   +0x03  title[28]      file name without extension (8-bit, zero padded)
//   +0x1f  0x00, 0x00     \  outer bank ($5000/$5100) used while the stub
//   +0x21  PRG 16K banks   > copies CHR to CHR-RAM; +0x22 is the CHR 8K bank
//   +0x22  CHR 8K banks   /  count (copy loop length)
//   +0x23  0x00           -> $5000 when starting the game
//   +0x24  0x00           -> $5100
//   +0x25  PRG banks - 1  -> $5200 (PRG mask)
//   +0x26  CHR banks - 1  -> $5400 (0 if the header had no CHR)
//   +0x27  0x00           -> $5500
//   +0x28  mapper number  -> $5600 (mapper mode)
//   +0x29  flags          -> $5700: bit0 battery/WRAM, bits3-4 mirroring
//                         (0x10 vertical, 0x18 horizontal), bit7 always set
#pragma once

#include <QByteArray>
#include <QString>
#include <cstdint>

namespace nesrom {

constexpr int kStubSize = 0x1000;
constexpr int kInfoSize = 0x40;            // bytes of $F000 read back for info/dump
constexpr qint64 kMaxFlashFile = 0xC0010;  // the original's ROM buffer: 768 KiB + header

// The 4 KiB loader template: by default nesflash's own loader
// (resources/loader.bin, built from loader/loader.s). setLoaderStubFile()
// switches to a file instead, for example the original stub extracted from
// nes_flash_20250304.exe with tools/extract_stub.py.
QByteArray loaderStub();
void setLoaderStubFile(const QString &path);
QString loaderStubFile();   // empty when the built-in loader is used

struct FlashImage {
    QByteArray payload;   // file contents after the 16-byte header (written to flash)
    QByteArray stub;      // patched 4 KiB loader stub (written to $F000)
    QByteArray title;     // 8-bit title stored in the stub
    qint64 fileSize = 0;  // bytes read from the file, header included
    int prgBanks = 0;
    int chrBanks = 0;
    int mapper = 0;
};

// Parses an iNES file and builds the flash image. Only mappers 0-4 and 7 are
// supported by the cart, exactly as in the original.
bool buildFlashImage(const QString &path, FlashImage *out, QString *error);

struct CartInfo {
    QByteArray title;
    int prgBanks = 0;   // 16 KiB units
    int chrBanks = 0;   // 8 KiB units
    int mapper = 0;
    uint8_t flags = 0;

    int prgBytes() const { return prgBanks * 0x4000; }
    int chrBytes() const { return chrBanks * 0x2000; }
};

// Parses the 64 bytes read from $F000. Returns false if the "852" signature
// is missing (blank or foreign cartridge).
bool parseCartInfo(const QByteArray &raw, CartInfo *out);

// Builds the 16-byte iNES header written in front of a ROM dump.
QByteArray dumpHeader(const CartInfo &info);

} // namespace nesrom

uint32_t crc32(const void *data, size_t len);
