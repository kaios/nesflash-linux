// Entry point, recreated from 0x4044b0: a QTabWidget with a single "NES" tab.
#include <QApplication>
#include <QCommandLineParser>
#include <QIcon>
#include <QTabWidget>

#include "maintab.h"
#include "nesrom.h"

#include <cstdio>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("nesflash"));
    QApplication::setApplicationVersion(QStringLiteral(NESFLASH_VERSION));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("NES flash-cart programmer (Linux port of nes_flash_20250304.exe)"));
    parser.addHelpOption();
    parser.addVersionOption();
    QCommandLineOption portOpt({QStringLiteral("p"), QStringLiteral("port")},
                               QStringLiteral("Serial device of the programmer (default: auto-detect USB 0483:5751)."),
                               QStringLiteral("device"));
    parser.addOption(portOpt);
    QCommandLineOption stubOpt(QStringLiteral("stub"),
                               QStringLiteral("Write this 4096-byte loader stub to the cart instead of the built-in one "
                                              "(for example the original, extracted with nesflash-extract-stub)."),
                               QStringLiteral("file"));
    parser.addOption(stubOpt);
    parser.process(app);

    QString stub = parser.value(stubOpt);
    if (stub.isEmpty())
        stub = qEnvironmentVariable("NESFLASH_STUB");
    if (!stub.isEmpty()) {
        nesrom::setLoaderStubFile(stub);
        if (nesrom::loaderStub().size() != nesrom::kStubSize) {
            fprintf(stderr, "nesflash: %s is not a readable %d-byte loader stub\n",
                    qPrintable(stub), nesrom::kStubSize);
            return 2;
        }
    }

    QString port = parser.value(portOpt);
    if (port.isEmpty())
        port = qEnvironmentVariable("NESFLASH_PORT");

    const QIcon icon(QStringLiteral(":/images/nesflash.png"));
    QApplication::setWindowIcon(icon);

    QTabWidget window;
    window.setWindowTitle(QStringLiteral("Flashkit Series Client V2.0 (Linux)"));
    window.addTab(new MainTab(port), icon, QStringLiteral("NES"));
    window.show();
    return app.exec();
}
