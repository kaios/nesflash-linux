# qmake project for the Linux port of nes_flash_20250304.exe
TEMPLATE = app
TARGET = nesflash
QT += widgets
CONFIG += c++17 warn_on release
VERSION = 2.0.20250304
DEFINES += NESFLASH_VERSION=\\\"$$VERSION\\\" QT_NO_CAST_FROM_ASCII

SOURCES += src/main.cpp src/maintab.cpp src/device.cpp src/nesrom.cpp src/operations.cpp
HEADERS += src/maintab.h src/device.h src/nesrom.h src/operations.h
RESOURCES += resources/resources.qrc

isEmpty(PREFIX): PREFIX = /usr
target.path = $$PREFIX/bin
desktop.path = $$PREFIX/share/applications
desktop.files = data/nesflash.desktop
icon.path = $$PREFIX/share/icons/hicolor/256x256/apps
icon.files = data/nesflash.png
svgicon.path = $$PREFIX/share/icons/hicolor/scalable/apps
svgicon.files = data/nesflash.svg
# copies the original loader stub out of the user's own nes_flash_20250304.exe
extract.path = $$PREFIX/bin
extract.extra = install -m 755 $$PWD/tools/extract_stub.py $(INSTALL_ROOT)$$PREFIX/bin/nesflash-extract-stub
INSTALLS += target desktop icon svgicon extract
