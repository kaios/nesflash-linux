// Low-level driver for the NES flash-cart programmer (USB VID 0483 / PID 5751).
//
// Reverse engineered from nes_flash_20250304.exe. The Windows tool locates the
// programmer as a USB CDC-ACM virtual COM port (hardware id
// "USB\VID_0483&PID_5751") and exchanges fixed 64-byte command packets with it.
// On Linux the same device appears as /dev/ttyACMn.
//
// Packet layout (host -> device, always 64 bytes, little endian):
//   [0]    0x55 (magic)
//   [1]    command
//   [2..3] CPU address
//   [4..5] length
//   [6..]  payload (max 58 bytes)
//
// Commands:
//   0x00 CPU read    -> device replies with <length> raw bytes (<= 0x2000)
//   0x02 CPU write   -> device replies with a 4-byte ack
//   0x03 flash cfg   -> four 16-bit unlock addresses at [12],[16],[20],[24]; 4-byte ack
//   0x04 flash write -> device replies with a 4-byte ack
//   0x80 reset       -> 4-byte ack
//   0x81 identify    -> 64-byte reply: 0xAA, then ASCII name starting "NES"
#pragma once

#include <QString>
#include <QStringList>
#include <cstddef>
#include <cstdint>

class Device {
public:
    static constexpr uint16_t kVendorId = 0x0483;
    static constexpr uint16_t kProductId = 0x5751;

    Device() = default;
    ~Device();
    Device(const Device &) = delete;
    Device &operator=(const Device &) = delete;

    // Finds and opens the programmer. If `port` is non-empty only that tty is
    // tried, otherwise every /dev/ttyACM* with a matching USB VID/PID is probed.
    bool open(const QString &port, QString *error);
    void close();
    bool isOpen() const { return m_fd >= 0; }

    QString name() const { return m_name; }
    QString portPath() const { return m_port; }
    QString lastError() const { return m_error; }

    // Protocol primitives (names follow the original's behaviour).
    bool reset();                                                   // 0x80
    bool cpuWrite(uint16_t addr, uint8_t value);                    // 0x02, 1 byte
    bool cpuWrite(uint16_t addr, const uint8_t *data, size_t len);  // 0x02, chunked
    bool cpuRead(uint16_t addr, uint8_t *data, size_t len);         // 0x00, chunked
    bool flashWrite(uint16_t addr, uint8_t value);                  // 0x04, 1 byte
    bool flashWrite(uint16_t addr, const uint8_t *data, size_t len);// 0x04, chunked
    bool flashConfig(uint16_t a, uint16_t b, uint16_t c, uint16_t d); // 0x03

    // Lists candidate tty device nodes whose USB parent matches VID/PID.
    static QStringList findPorts();

private:
    bool openPort(const QString &path, QString *error);
    bool identify(uint8_t reply[64]);
    bool transact(const uint8_t packet[64], uint8_t *reply, size_t replyLen, int timeoutMs);
    bool writeAll(const uint8_t *data, size_t len, int timeoutMs);
    bool readExact(uint8_t *data, size_t len, int timeoutMs);
    bool writeChunked(uint8_t cmd, uint16_t addr, const uint8_t *data, size_t len);
    bool fail(const QString &msg);

    int m_fd = -1;
    QString m_name;
    QString m_port;
    QString m_error;
};
