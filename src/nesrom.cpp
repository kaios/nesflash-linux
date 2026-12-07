#include "nesrom.h"

#include <QFile>
#include <QFileInfo>

#include <cstring>

namespace nesrom {

namespace {
QString g_stubFile;
}

void setLoaderStubFile(const QString &path)
{
    g_stubFile = path;
}

QString loaderStubFile()
{
    return g_stubFile;
}

QByteArray loaderStub()
{
    QFile f(g_stubFile.isEmpty() ? QStringLiteral(":/data/loader.bin") : g_stubFile);
    if (!f.open(QIODevice::ReadOnly))
        return QByteArray();
    return f.read(kStubSize + 1);
}

bool buildFlashImage(const QString &path, FlashImage *out, QString *error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("Can not open file: %1").arg(f.errorString());
        return false;
    }
    if (f.size() > kMaxFlashFile) {
        // The original silently truncated files to 0xC0010 bytes; refuse instead.
        *error = QStringLiteral("ROM file too large (%1 bytes, maximum %2).").arg(f.size()).arg(kMaxFlashFile);
        return false;
    }
    const QByteArray file = f.readAll();
    if (file.size() < 16 || std::memcmp(file.constData(), "NES\x1a", 4) != 0) {
        *error = QStringLiteral("NES file format error.");
        return false;
    }

    const auto *h = reinterpret_cast<const uint8_t *>(file.constData());
    const uint8_t prg = h[4];
    const uint8_t chr = h[5];
    const uint8_t mapper = uint8_t((h[7] & 0xF0) + (h[6] >> 4));
    const uint8_t mirroring = uint8_t(((~h[6] & 1) + 2) << 3); // vertical 0x10, horizontal 0x18
    const uint8_t battery = (h[6] >> 1) & 1;

    const QByteArray original = loaderStub();
    if (original.size() != kStubSize) {
        *error = g_stubFile.isEmpty()
            ? QStringLiteral("internal error: loader stub missing")
            : QStringLiteral("Can not use the loader stub %1: it must be a readable file of exactly %2 bytes.")
                  .arg(g_stubFile).arg(kStubSize);
        return false;
    }
    uint8_t s[kStubSize];
    std::memcpy(s, original.constData(), kStubSize);

    // Title = file name without its last extension (what _splitpath_s returns), 28 bytes max.
    QByteArray title = QFileInfo(path).completeBaseName().toLocal8Bit().left(28);

    std::memcpy(s, "852", 3);
    std::memset(s + 0x03, 0, 28);
    std::memcpy(s + 0x03, title.constData(), size_t(title.size()));
    s[0x1f] = 0;
    s[0x20] = 0;
    s[0x21] = prg;
    s[0x22] = chr;
    s[0x23] = 0;
    s[0x24] = 0;
    s[0x25] = uint8_t(prg - 1);
    s[0x26] = (uint8_t(chr - 1) == 0xFF) ? 0 : uint8_t(chr - 1);
    s[0x27] = 0;
    s[0x28] = mapper;
    s[0x29] = uint8_t(battery | mirroring | 0x80);

    if (!(mapper < 5 || mapper == 7)) {
        *error = QStringLiteral("NES map error.(%1) - only mappers 0, 1, 2, 3, 4 and 7 are supported.").arg(mapper);
        return false;
    }

    out->payload = file.mid(16);
    out->stub = QByteArray(reinterpret_cast<const char *>(s), kStubSize);
    out->title = title;
    out->fileSize = file.size();
    out->prgBanks = prg;
    out->chrBanks = chr;
    out->mapper = mapper;
    return true;
}

bool parseCartInfo(const QByteArray &raw, CartInfo *out)
{
    if (raw.size() < kInfoSize || std::memcmp(raw.constData(), "852", 3) != 0)
        return false;
    uint8_t s[kInfoSize];
    std::memcpy(s, raw.constData(), kInfoSize);
    const char *t = reinterpret_cast<const char *>(s + 3);
    out->title = QByteArray(t, int(strnlen(t, 28)));
    out->chrBanks = s[0x22];
    out->prgBanks = s[0x25] + 1;
    out->mapper = s[0x28];
    out->flags = s[0x29];
    return true;
}

QByteArray dumpHeader(const CartInfo &info)
{
    QByteArray hdr(16, '\0');
    auto *h = reinterpret_cast<uint8_t *>(hdr.data());
    std::memcpy(h, "NES\x1a", 4);
    h[4] = uint8_t(info.prgBanks);
    h[5] = uint8_t(info.chrBanks);
    // Flags 6: mapper low nibble, battery bit, mirroring bit.
    // NOTE: the original computes the mirroring bit as (flags >> 3) & 1, which
    // inverts it relative to how it was stored when flashing (0x10 = vertical).
    // We emit the correct iNES value so dumps round-trip.
    const uint8_t vertical = ((info.flags >> 3) & 1) ? 0 : 1;
    h[6] = uint8_t(((info.mapper & 0x0F) << 4) | ((info.flags & 1) << 1) | vertical);
    h[7] = uint8_t(info.mapper & 0xF0);
    return hdr;
}

} // namespace nesrom

uint32_t crc32(const void *data, size_t len)
{
    struct Table {
        uint32_t v[256];
        Table()
        {
            for (uint32_t i = 0; i < 256; ++i) {
                uint32_t c = i;
                for (int k = 0; k < 8; ++k)
                    c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
                v[i] = c;
            }
        }
    };
    static const Table t; // thread-safe initialisation
    const uint32_t *table = t.v;
    uint32_t crc = 0xFFFFFFFFu;
    const auto *p = static_cast<const uint8_t *>(data);
    for (size_t i = 0; i < len; ++i)
        crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}
