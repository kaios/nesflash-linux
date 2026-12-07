#include "operations.h"

#include "device.h"
#include "nesrom.h"

#include <QByteArray>
#include <QFile>
#include <QSaveFile>
#include <QThread>

#include <algorithm>

namespace {

constexpr uint16_t kSramAddr = 0x6000;
constexpr int kSramSize = 0x2000;
constexpr uint32_t kWindow = 0x8000; // 32 KiB flash window at $8000

#define CHECK(expr)                                                    \
    do {                                                               \
        if (!(expr)) {                                                 \
            r.err(QStringLiteral("Device error: ") + dev.lastError()); \
            return false;                                              \
        }                                                              \
    } while (0)

bool openDevice(Device &dev, const QString &port, Reporter &r, bool threadStyle)
{
    QString error;
    if (!dev.open(port, &error)) {
        if (threadStyle)
            r.err(QStringLiteral("open device error: ") + error);
        else
            r.err(QStringLiteral("Open device error. ") + error);
        return false;
    }
    if (threadStyle)
        r.msg(QStringLiteral("open device ok: ") + dev.name() + QStringLiteral(" (") + dev.portPath() + QLatin1Char(')'));
    else
        r.msg(QStringLiteral("Open device: ") + dev.name() + QStringLiteral(" (") + dev.portPath() + QLatin1Char(')'));
    return true;
}

// Selects the loader-stub bank and reads the 64-byte metadata block at $F000.
bool readCartHeader(Device &dev, Reporter &r, QByteArray *raw)
{
    CHECK(dev.reset());
    CHECK(dev.cpuWrite(0x5000, 0xFF));
    CHECK(dev.cpuWrite(0x5100, 0xE0));
    CHECK(dev.cpuWrite(0x5200, 0x1F));
    CHECK(dev.cpuWrite(0x5400, 0x1F));
    CHECK(dev.cpuWrite(0x5600, 0x04));
    raw->resize(nesrom::kInfoSize);
    CHECK(dev.cpuRead(0xF000, reinterpret_cast<uint8_t *>(raw->data()), nesrom::kInfoSize));
    return true;
}

// Maps the 32 KiB flash window containing linear offset `off` to $8000.
bool selectWindow(Device &dev, Reporter &r, uint32_t off)
{
    if ((off & 0x7FFFF) == 0) {
        CHECK(dev.cpuWrite(0x5000, uint8_t(off >> 22)));
        CHECK(dev.cpuWrite(0x5100, uint8_t(off >> 14)));
    }
    CHECK(dev.cpuWrite(0x8001, uint8_t(off >> 15)));
    return true;
}

bool writeFile(const QString &path, const QByteArray &data)
{
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    if (f.write(data) != data.size())
        return false;
    return f.commit();
}

QString crcText(qint64 size, uint32_t crc)
{
    return QStringLiteral("Save file %1 Bytes(CRC32:0x%2):").arg(size).arg(crc, 0, 16);
}

const QString kNotFlashCart = QStringLiteral(
    "The cartridge data is empty or the cartridge is a non-standard flash card.");

} // namespace

namespace ops {

bool readRom(const QString &port, const QString &outPath, Reporter &r)
{
    Device dev;
    if (!openDevice(dev, port, r, true))
        return false;
    r.msg(QStringLiteral("Dump rom file to:") + outPath);

    QByteArray raw;
    if (!readCartHeader(dev, r, &raw))
        return false;
    nesrom::CartInfo info;
    if (!nesrom::parseCartInfo(raw, &info)) {
        r.err(kNotFlashCart);
        return false;
    }

    const uint32_t total = uint32_t(info.prgBytes() + info.chrBytes());
    r.msg(QStringLiteral("Start dump..."));
    r.progress(0, 1);

    QByteArray rom = nesrom::dumpHeader(info);
    rom.resize(16 + int(total));
    auto *data = reinterpret_cast<uint8_t *>(rom.data()) + 16;

    CHECK(dev.cpuWrite(0x5200, 0x1F));
    CHECK(dev.cpuWrite(0x5600, 0x07));
    const int chunks = int((total + kWindow - 1) / kWindow);
    for (uint32_t off = 0; off < total; off += kWindow) {
        const uint32_t len = std::min(kWindow, total - off);
        if (!selectWindow(dev, r, off))
            return false;
        CHECK(dev.cpuRead(0x8000, data + off, len));
        r.progress(int(off / kWindow) + 1, chunks);
    }

    const uint32_t crc = crc32(rom.constData(), size_t(rom.size()));
    if (!writeFile(outPath, rom)) {
        r.err(QStringLiteral("Can not write file :") + outPath);
        r.progress(1, 1);
        return false;
    }
    r.msg(crcText(rom.size(), crc));
    r.msg(outPath);
    r.progress(1, 1);
    return true;
}

bool writeRom(const QString &port, const QString &romPath, Reporter &r)
{
    Device dev;
    if (!openDevice(dev, port, r, true))
        return false;
    r.msg(QStringLiteral("Flash:") + romPath);

    nesrom::FlashImage img;
    QString error;
    if (!nesrom::buildFlashImage(romPath, &img, &error)) {
        r.err(error);
        r.err(QStringLiteral("ROM file or cartridge error."));
        return false;
    }

    // Read the flash chip ID (autoselect) and CFI size, as the original does.
    uint8_t id[0x20], cfi[0x80];
    CHECK(dev.flashWrite(0x8000, 0xF0));
    CHECK(dev.flashWrite(0x8AAA, 0xAA));
    CHECK(dev.flashWrite(0x8555, 0x55));
    CHECK(dev.flashWrite(0x8AAA, 0x90));
    CHECK(dev.cpuRead(0x8000, id, sizeof id));
    CHECK(dev.flashWrite(0x8000, 0xF0));
    CHECK(dev.flashWrite(0x8AAA, 0x98));
    CHECK(dev.cpuRead(0x8000, cfi, sizeof cfi));
    CHECK(dev.flashWrite(0x8000, 0xF0));

    r.msg(QStringLiteral("Load rom file : ") + QString::fromLocal8Bit(img.title));
    r.msg(QString::number(img.fileSize) + QStringLiteral(" Bytes."));
    if (!nesrom::loaderStubFile().isEmpty())
        r.msg(QStringLiteral("Loader stub: ") + nesrom::loaderStubFile());
    r.msg(QString::asprintf("Flash ID is: %.2X %.2X %.2X %.2X", id[0], id[1], id[2], id[3]));
    (void)cfi; // the original reads the CFI size but never uses it

    // Chip erase (AMD/JEDEC command set).
    CHECK(dev.reset());
    CHECK(dev.cpuWrite(0x8000, 0xF0));
    CHECK(dev.cpuWrite(0x8AAA, 0xAA));
    CHECK(dev.cpuWrite(0x8555, 0x55));
    CHECK(dev.cpuWrite(0x8AAA, 0x80));
    CHECK(dev.cpuWrite(0x8AAA, 0xAA));
    CHECK(dev.cpuWrite(0x8555, 0x55));
    CHECK(dev.cpuWrite(0x8AAA, 0x10));
    r.progress(0, 0);
    r.msg(QStringLiteral("Erase chip..."));

    int seconds = 0;
    for (;;) {
        QThread::sleep(1);
        ++seconds;
        uint8_t st[4];
        CHECK(dev.cpuRead(0x8000, st, sizeof st));
        if (st[0] == 0xFF && st[1] == 0xFF && st[2] == 0xFF && st[3] == 0xFF)
            break;
        if (seconds >= kEraseTimeoutSec) {
            r.err(QStringLiteral("Erase timeout after %1 seconds.").arg(seconds));
            return false;
        }
    }
    r.progress(1, 1);
    r.msg(QStringLiteral("Erase finished."));

    // Program the payload in 32 KiB windows.
    CHECK(dev.flashConfig(0x8000, 0x8AAA, 0x8555, 0x8AAA));
    r.msg(QStringLiteral("Flashing..."));
    CHECK(dev.cpuWrite(0x5200, 0x1F));
    CHECK(dev.cpuWrite(0x5600, 0x07));
    r.progress(0, 1);

    const uint32_t total = uint32_t(img.payload.size());
    const auto *data = reinterpret_cast<const uint8_t *>(img.payload.constData());
    const int chunks = int((total + kWindow - 1) / kWindow);
    for (uint32_t off = 0; off < total; off += kWindow) {
        const uint32_t len = std::min(kWindow, total - off);
        if (!selectWindow(dev, r, off))
            return false;
        CHECK(dev.flashWrite(0x8000, data + off, len));
        r.progress(int(off / kWindow) + 1, chunks);
    }

    // Write the patched loader stub at $F000 of the last bank.
    CHECK(dev.reset());
    CHECK(dev.cpuWrite(0x5000, 0xFF));
    CHECK(dev.cpuWrite(0x5100, 0xFE));
    CHECK(dev.cpuWrite(0x5600, 0x07));
    CHECK(dev.cpuWrite(0x5200, 0x01));
    CHECK(dev.cpuWrite(0x8000, 0x00));
    CHECK(dev.flashWrite(0xF000, reinterpret_cast<const uint8_t *>(img.stub.constData()), size_t(img.stub.size())));
    r.progress(1, 1);
    return true;
}

bool readRam(const QString &port, const QString &outPath, Reporter &r)
{
    Device dev;
    if (!openDevice(dev, port, r, false))
        return false;
    CHECK(dev.reset());
    CHECK(dev.cpuWrite(0x5700, 0x01));
    CHECK(dev.cpuWrite(0x5500, 0x00));
    r.progress(0, 1);
    r.msg(QStringLiteral("Start read save to file:") + outPath);

    QByteArray sram(kSramSize, '\0');
    CHECK(dev.cpuRead(kSramAddr, reinterpret_cast<uint8_t *>(sram.data()), kSramSize));
    r.msg(QStringLiteral("Read finished."));
    r.progress(1, 1);

    const uint32_t crc = crc32(sram.constData(), size_t(sram.size()));
    if (!writeFile(outPath, sram)) {
        r.err(QStringLiteral("Can not write file :") + outPath);
        return false;
    }
    r.msg(crcText(sram.size(), crc));
    r.msg(outPath);
    return true;
}

bool writeRam(const QString &port, const QString &inPath, Reporter &r)
{
    Device dev;
    if (!openDevice(dev, port, r, false))
        return false;
    CHECK(dev.reset());
    CHECK(dev.cpuWrite(0x5700, 0x01));
    CHECK(dev.cpuWrite(0x5500, 0x00));

    r.msg(QStringLiteral("Read save file..."));
    QFile f(inPath);
    QByteArray sram;
    if (f.open(QIODevice::ReadOnly))
        sram = f.read(kSramSize);
    if (sram.size() != kSramSize) {
        r.err(QStringLiteral("Read save file failure... (the save file must be at least 8192 bytes)"));
        return false;
    }
    r.msg(QStringLiteral("Read save success..."));
    r.progress(0, 1);
    r.msg(QStringLiteral("Start write save from:") + inPath);

    CHECK(dev.cpuWrite(kSramAddr, reinterpret_cast<const uint8_t *>(sram.constData()), kSramSize));
    r.msg(QStringLiteral("Write finished."));
    const uint32_t want = crc32(sram.constData(), size_t(sram.size()));
    r.progress(1, 2);

    r.msg(QStringLiteral("Check writen."));
    QByteArray back(kSramSize, '\0');
    CHECK(dev.cpuRead(kSramAddr, reinterpret_cast<uint8_t *>(back.data()), kSramSize));
    r.progress(2, 2);
    if (crc32(back.constData(), size_t(back.size())) != want) {
        r.err(QStringLiteral("Check error."));
        return false;
    }
    r.ok(QStringLiteral("Check success."));
    return true;
}

bool cartInfo(const QString &port, Reporter &r)
{
    Device dev;
    if (!openDevice(dev, port, r, false))
        return false;
    QByteArray raw;
    if (!readCartHeader(dev, r, &raw))
        return false;
    nesrom::CartInfo info;
    if (!nesrom::parseCartInfo(raw, &info)) {
        r.err(kNotFlashCart);
        return false;
    }
    r.msg(QStringLiteral("Title: ") + QString::fromLocal8Bit(info.title));
    r.msg(QStringLiteral("MAP: ") + QString::number(info.mapper));
    r.msg(QStringLiteral("PRG: ") + QString::number(info.prgBytes()));
    r.msg(QStringLiteral("CHR: ") + QString::number(info.chrBytes()));
    return true;
}

} // namespace ops
