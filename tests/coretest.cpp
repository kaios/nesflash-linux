// End-to-end test of the operations layer against tools/mock_programmer.py.
// Usage: coretest <pty-path> <scratch-dir>
#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QRandomGenerator>
#include <QStringList>

#include <cstdio>

#include "../src/nesrom.h"
#include "../src/operations.h"

namespace {

struct LogReporter : Reporter {
    QStringList lines;
    void msg(const QString &t) override { add(QStringLiteral("  msg  "), t); }
    void ok(const QString &t) override { add(QStringLiteral("  ok   "), t); }
    void err(const QString &t) override { add(QStringLiteral("  ERR  "), t); }
    void progress(int, int) override {}
    void add(const QString &tag, const QString &t)
    {
        lines << t;
        std::printf("%s%s\n", qPrintable(tag), qPrintable(t));
    }
};

int failures = 0;

void check(bool cond, const char *what)
{
    std::printf("[%s] %s\n", cond ? "PASS" : "FAIL", what);
    if (!cond)
        ++failures;
}

QByteArray randomBytes(int n)
{
    QByteArray b(n, '\0');
    for (int i = 0; i < n; ++i)
        b[i] = char(QRandomGenerator::global()->bounded(256));
    return b;
}

QByteArray makeRom(int prg, int chr, uint8_t flags6)
{
    QByteArray h(16, '\0');
    h[0] = 'N'; h[1] = 'E'; h[2] = 'S'; h[3] = 0x1a;
    h[4] = char(prg); h[5] = char(chr); h[6] = char(flags6);
    return h + randomBytes(prg * 0x4000 + chr * 0x2000);
}

void writeFile(const QString &p, const QByteArray &d)
{
    QFile f(p);
    f.open(QIODevice::WriteOnly);
    f.write(d);
}

QByteArray readFile(const QString &p)
{
    QFile f(p);
    f.open(QIODevice::ReadOnly);
    return f.readAll();
}

void roundTrip(const QString &port, const QString &dir, const char *name, int prg, int chr, uint8_t flags6, int mapper)
{
    std::printf("\n== ROM round trip: %s (PRG %dK, CHR %dK, mapper %d)\n", name, prg * 16, chr * 8, mapper);
    const QString romPath = dir + QLatin1Char('/') + QLatin1String(name) + QStringLiteral(".nes");
    const QByteArray rom = makeRom(prg, chr, flags6);
    writeFile(romPath, rom);

    LogReporter w;
    check(ops::writeRom(port, romPath, w), "writeRom succeeds");

    LogReporter i;
    check(ops::cartInfo(port, i), "cartInfo succeeds after flashing");
    check(i.lines.contains(QStringLiteral("Title: ") + QLatin1String(name)), "cartInfo title");
    check(i.lines.contains(QStringLiteral("MAP: %1").arg(mapper)), "cartInfo mapper");
    check(i.lines.contains(QStringLiteral("PRG: %1").arg(prg * 0x4000)), "cartInfo PRG size");
    check(i.lines.contains(QStringLiteral("CHR: %1").arg(chr * 0x2000)), "cartInfo CHR size");

    LogReporter d;
    const QString dumpPath = dir + QStringLiteral("/dump.nes");
    check(ops::readRom(port, dumpPath, d), "readRom succeeds");
    const QByteArray dump = readFile(dumpPath);
    check(dump.size() == rom.size(), "dump size matches");
    check(dump.mid(16) == rom.mid(16), "dump payload identical");
    check(dump.left(16) == rom.left(16), "dump header identical (incl. mirroring/battery)");
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    if (argc < 3) {
        std::fprintf(stderr, "usage: coretest <pty> <dir>\n");
        return 2;
    }
    const QString port = QString::fromLocal8Bit(argv[1]);
    const QString dir = QString::fromLocal8Bit(argv[2]);
    QDir().mkpath(dir);

    std::printf("== blank cartridge\n");
    LogReporter b;
    check(!ops::cartInfo(port, b), "cartInfo reports blank cartridge");
    check(b.lines.join(QLatin1Char('\n')).contains(QStringLiteral("non-standard flash card")), "blank message");

    std::printf("\n== device not present\n");
    LogReporter n;
    check(!ops::cartInfo(QStringLiteral("/dev/does-not-exist"), n), "missing port fails cleanly");

    roundTrip(port, dir, "Test Game", 8, 16, 0x43, 4);      // MMC3, vertical, battery
    roundTrip(port, dir, "nrom", 1, 1, 0x00, 0);             // 24K: partial window, horizontal
    roundTrip(port, dir, "big unrom", 32, 8, 0x21, 2);      // 576K: crosses 512K outer bank
    roundTrip(port, dir, "axrom", 16, 0, 0x70, 7);          // CHR-less

    std::printf("\n== loader stub\n");
    {
        const QString romPath = dir + QStringLiteral("/stubtest.nes");
        writeFile(romPath, makeRom(2, 1, 0x01));
        const QByteArray builtIn = nesrom::loaderStub();
        check(builtIn.size() == nesrom::kStubSize, "built-in loader is 4096 bytes");
        check(uint8_t(builtIn[0xFFC]) == 0x00 && uint8_t(builtIn[0xFFD]) == 0xF4, "built-in loader starts at $F400");
        nesrom::FlashImage img;
        QString error;
        check(nesrom::buildFlashImage(romPath, &img, &error), "image with the built-in loader");
        check(img.stub.left(3) == QByteArray("852") && img.stub.mid(0x40) == builtIn.mid(0x40),
              "image holds the metadata and the built-in loader");

        // --stub: another 4096-byte loader is used as given, with the metadata patched in
        QByteArray custom = randomBytes(nesrom::kStubSize);
        const QString customPath = dir + QStringLiteral("/custom_stub.bin");
        writeFile(customPath, custom);
        nesrom::setLoaderStubFile(customPath);
        nesrom::FlashImage img2;
        check(nesrom::buildFlashImage(romPath, &img2, &error), "image with a loader from --stub");
        check(img2.stub.mid(0x40) == custom.mid(0x40) && img2.stub.left(3) == QByteArray("852") &&
                  uint8_t(img2.stub[0x21]) == 2 && uint8_t(img2.stub[0x22]) == 1,
              "--stub loader used, metadata patched in");

        const QString shortStub = dir + QStringLiteral("/short_stub.bin");
        writeFile(shortStub, randomBytes(100));
        nesrom::setLoaderStubFile(shortStub);
        nesrom::FlashImage img3;
        check(!nesrom::buildFlashImage(romPath, &img3, &error) && error.contains(QStringLiteral("exactly 4096")),
              "short --stub file rejected");
        nesrom::setLoaderStubFile(QString());
    }

    std::printf("\n== unsupported mapper\n");
    const QString m5 = dir + QStringLiteral("/mmc5.nes");
    writeFile(m5, makeRom(2, 1, 0x50));
    LogReporter u;
    check(!ops::writeRom(port, m5, u), "mapper 5 rejected");

    std::printf("\n== too large\n");
    const QString huge = dir + QStringLiteral("/huge.nes");
    writeFile(huge, makeRom(48, 8, 0x00));                   // 832K > 768K limit
    LogReporter t;
    check(!ops::writeRom(port, huge, t), "oversized ROM rejected");

    std::printf("\n== save RAM\n");
    const QString sav = dir + QStringLiteral("/in.sav");
    const QByteArray sram = randomBytes(0x2000);
    writeFile(sav, sram);
    LogReporter ws;
    check(ops::writeRam(port, sav, ws), "writeRam succeeds (verify CRC)");
    LogReporter rs;
    const QString out = dir + QStringLiteral("/out.sav");
    check(ops::readRam(port, out, rs), "readRam succeeds");
    check(readFile(out) == sram, "save round trip identical");
    const QString shortSav = dir + QStringLiteral("/short.sav");
    writeFile(shortSav, randomBytes(100));
    LogReporter ss;
    check(!ops::writeRam(port, shortSav, ss), "short save file rejected");

    std::printf("\n%s: %d failure(s)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
