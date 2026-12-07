#include "device.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

namespace {

constexpr size_t kPacket = 64;
constexpr size_t kMaxPayload = 0x3a;    // 58 bytes of data per write packet
constexpr size_t kMaxReadChunk = 0x2000; // largest single read request
constexpr int kAckTimeoutMs = 2000;

int64_t nowMs()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return int64_t(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

QString readSysfs(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QString();
    return QString::fromLatin1(f.readAll()).trimmed();
}

void putLe16(uint8_t *p, uint16_t v)
{
    p[0] = uint8_t(v);
    p[1] = uint8_t(v >> 8);
}

void makeHeader(uint8_t pkt[kPacket], uint8_t cmd, uint16_t addr, uint16_t len)
{
    std::memset(pkt, 0, kPacket);
    pkt[0] = 0x55;
    pkt[1] = cmd;
    putLe16(pkt + 2, addr);
    putLe16(pkt + 4, len);
}

} // namespace

Device::~Device()
{
    close();
}

QStringList Device::findPorts()
{
    QStringList result;
    QDir dir(QStringLiteral("/sys/class/tty"));
    const QStringList ttys = dir.entryList({QStringLiteral("ttyACM*")}, QDir::Dirs | QDir::System);
    for (const QString &tty : ttys) {
        // /sys/class/tty/ttyACMn/device -> USB interface; its parent is the USB device.
        const QString iface = QFileInfo(dir.filePath(tty) + QStringLiteral("/device")).canonicalFilePath();
        if (iface.isEmpty())
            continue;
        const QString usbdev = QFileInfo(iface).path();
        bool okV = false, okP = false;
        const uint vid = readSysfs(usbdev + QStringLiteral("/idVendor")).toUInt(&okV, 16);
        const uint pid = readSysfs(usbdev + QStringLiteral("/idProduct")).toUInt(&okP, 16);
        if (okV && okP && vid == kVendorId && pid == kProductId)
            result << QStringLiteral("/dev/") + tty;
    }
    result.sort();
    return result;
}

bool Device::open(const QString &port, QString *error)
{
    close();
    QStringList candidates;
    if (!port.isEmpty())
        candidates << port;
    else
        candidates = findPorts();

    if (candidates.isEmpty()) {
        if (error)
            *error = QStringLiteral("no programmer found (USB %1:%2 not connected?)")
                         .arg(kVendorId, 4, 16, QLatin1Char('0'))
                         .arg(kProductId, 4, 16, QLatin1Char('0'));
        return false;
    }

    QString lastErr;
    for (const QString &path : candidates) {
        QString err;
        if (openPort(path, &err)) {
            // The original sends the identify command twice: first it checks the
            // "NES" signature, then it checks the 0xAA status byte and reads the name.
            uint8_t reply[kPacket];
            if (identify(reply) && std::memcmp(reply + 1, "NES", 3) == 0 &&
                identify(reply) && reply[0] == 0xAA) {
                reply[0x0e] = 0; // the original truncates the name at byte 13
                reply[0x19] = 0;
                QString name;
                for (size_t i = 1; i < kPacket && reply[i] != 0 && reply[i] < 0x80; ++i)
                    name += QLatin1Char(char(reply[i]));
                m_name = name;
                m_port = path;
                return true;
            }
            err = QStringLiteral("%1: device did not answer the identify command").arg(path);
            close();
        }
        lastErr = err;
    }
    if (error)
        *error = lastErr;
    return false;
}

bool Device::openPort(const QString &path, QString *error)
{
    const QByteArray p = QFile::encodeName(path);
    int fd = ::open(p.constData(), O_RDWR | O_NOCTTY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) {
        const int e = errno;
        if (error) {
            *error = QStringLiteral("%1: %2").arg(path, QString::fromLocal8Bit(strerror(e)));
            if (e == EACCES)
                *error += QStringLiteral(" (install the nesflash udev rule or add your user to the 'dialout' group)");
        }
        return false;
    }

    termios tio;
    if (tcgetattr(fd, &tio) == 0) {
        cfmakeraw(&tio);
        tio.c_cflag |= CLOCAL | CREAD;
        tio.c_cflag &= ~CRTSCTS;
        tio.c_cc[VMIN] = 0;
        tio.c_cc[VTIME] = 0;
        cfsetispeed(&tio, B115200); // ignored by CDC-ACM, but keep it sane
        cfsetospeed(&tio, B115200);
        tcsetattr(fd, TCSANOW, &tio);
    }
    tcflush(fd, TCIOFLUSH);
    m_fd = fd;
    return true;
}

void Device::close()
{
    if (m_fd >= 0) {
        ::close(m_fd);
        m_fd = -1;
    }
    m_name.clear();
    m_port.clear();
}

bool Device::fail(const QString &msg)
{
    m_error = msg;
    return false;
}

bool Device::writeAll(const uint8_t *data, size_t len, int timeoutMs)
{
    const int64_t deadline = nowMs() + timeoutMs;
    size_t done = 0;
    while (done < len) {
        ssize_t n = ::write(m_fd, data + done, len - done);
        if (n > 0) {
            done += size_t(n);
            continue;
        }
        if (n < 0 && errno != EAGAIN && errno != EINTR)
            return fail(QStringLiteral("write failed: %1").arg(QString::fromLocal8Bit(strerror(errno))));
        const int64_t left = deadline - nowMs();
        if (left <= 0)
            return fail(QStringLiteral("write timeout"));
        pollfd pfd{m_fd, POLLOUT, 0};
        poll(&pfd, 1, int(left));
    }
    return true;
}

bool Device::readExact(uint8_t *data, size_t len, int timeoutMs)
{
    const int64_t deadline = nowMs() + timeoutMs;
    size_t done = 0;
    while (done < len) {
        const int64_t left = deadline - nowMs();
        if (left <= 0)
            return fail(QStringLiteral("read timeout (%1 of %2 bytes)").arg(done).arg(len));
        pollfd pfd{m_fd, POLLIN, 0};
        int r = poll(&pfd, 1, int(left));
        if (r < 0 && errno != EINTR)
            return fail(QStringLiteral("poll failed: %1").arg(QString::fromLocal8Bit(strerror(errno))));
        if (r <= 0)
            continue;
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))
            return fail(QStringLiteral("device disconnected"));
        ssize_t n = ::read(m_fd, data + done, len - done);
        if (n > 0)
            done += size_t(n);
        else if (n < 0 && errno != EAGAIN && errno != EINTR)
            return fail(QStringLiteral("read failed: %1").arg(QString::fromLocal8Bit(strerror(errno))));
    }
    return true;
}

bool Device::transact(const uint8_t packet[kPacket], uint8_t *reply, size_t replyLen, int timeoutMs)
{
    if (m_fd < 0)
        return fail(QStringLiteral("device not open"));
    if (!writeAll(packet, kPacket, timeoutMs))
        return false;
    if (replyLen == 0)
        return true;
    return readExact(reply, replyLen, timeoutMs);
}

bool Device::identify(uint8_t reply[kPacket])
{
    uint8_t pkt[kPacket];
    makeHeader(pkt, 0x81, 0, 0);
    return transact(pkt, reply, kPacket, 1000);
}

bool Device::reset()
{
    uint8_t pkt[kPacket], ack[4];
    makeHeader(pkt, 0x80, 0, 0);
    return transact(pkt, ack, sizeof ack, kAckTimeoutMs);
}

bool Device::cpuWrite(uint16_t addr, uint8_t value)
{
    uint8_t pkt[kPacket], ack[4];
    makeHeader(pkt, 0x02, addr, 1);
    pkt[6] = value;
    return transact(pkt, ack, sizeof ack, kAckTimeoutMs);
}

bool Device::flashWrite(uint16_t addr, uint8_t value)
{
    uint8_t pkt[kPacket], ack[4];
    makeHeader(pkt, 0x04, addr, 1);
    pkt[6] = value;
    return transact(pkt, ack, sizeof ack, kAckTimeoutMs);
}

bool Device::writeChunked(uint8_t cmd, uint16_t addr, const uint8_t *data, size_t len)
{
    size_t done = 0;
    while (done < len) {
        const size_t n = std::min(kMaxPayload, len - done);
        uint8_t pkt[kPacket], ack[4];
        makeHeader(pkt, cmd, uint16_t(addr + done), uint16_t(n));
        std::memcpy(pkt + 6, data + done, n);
        // Note: the original reads this ack straight into the caller's source
        // buffer (overwriting 4 data bytes); we use a scratch buffer instead.
        if (!transact(pkt, ack, sizeof ack, kAckTimeoutMs))
            return false;
        done += n;
    }
    return true;
}

bool Device::cpuWrite(uint16_t addr, const uint8_t *data, size_t len)
{
    return writeChunked(0x02, addr, data, len);
}

bool Device::flashWrite(uint16_t addr, const uint8_t *data, size_t len)
{
    return writeChunked(0x04, addr, data, len);
}

bool Device::cpuRead(uint16_t addr, uint8_t *data, size_t len)
{
    size_t done = 0;
    while (done < len) {
        const size_t n = std::min(kMaxReadChunk, len - done);
        uint8_t pkt[kPacket];
        makeHeader(pkt, 0x00, uint16_t(addr + done), uint16_t(n));
        if (!transact(pkt, data + done, n, 3000))
            return false;
        done += n;
    }
    return true;
}

bool Device::flashConfig(uint16_t a, uint16_t b, uint16_t c, uint16_t d)
{
    uint8_t pkt[kPacket], ack[4];
    makeHeader(pkt, 0x03, 0, 0);
    putLe16(pkt + 12, a);
    putLe16(pkt + 16, b);
    putLe16(pkt + 20, c);
    putLe16(pkt + 24, d);
    return transact(pkt, ack, sizeof ack, kAckTimeoutMs);
}
