TEMPLATE = app
TARGET = coretest
QT = core
CONFIG += c++17 console warn_on
DEFINES += QT_NO_CAST_FROM_ASCII
SOURCES += coretest.cpp ../src/device.cpp ../src/nesrom.cpp ../src/operations.cpp
HEADERS += ../src/device.h ../src/nesrom.h ../src/operations.h
RESOURCES += ../resources/resources.qrc
