// The five cartridge operations of the original tool, independent of the GUI.
// Each one mirrors the corresponding routine in nes_flash_20250304.exe:
//   readRom   - DumpThread::run   (0x4047d0)
//   writeRom  - FlashThread::run  (0x405230)
//   readRam   - push_read_save    (0x403800)
//   writeRam  - push_write_save   (0x403e60)
//   cartInfo  - push_info         (0x403320)
#pragma once

#include <QString>

class Reporter {
public:
    virtual ~Reporter() = default;
    virtual void msg(const QString &text) = 0;   // normal log line
    virtual void ok(const QString &text) = 0;    // success log line
    virtual void err(const QString &text) = 0;   // error log line
    virtual void progress(int value, int maximum) = 0; // maximum 0 = busy
};

namespace ops {

// `port` may be empty to auto-detect the programmer.
bool readRom(const QString &port, const QString &outPath, Reporter &r);
bool writeRom(const QString &port, const QString &romPath, Reporter &r);
bool readRam(const QString &port, const QString &outPath, Reporter &r);
bool writeRam(const QString &port, const QString &inPath, Reporter &r);
bool cartInfo(const QString &port, Reporter &r);

// Seconds to wait for chip erase before giving up (the original waits forever).
constexpr int kEraseTimeoutSec = 300;

} // namespace ops
