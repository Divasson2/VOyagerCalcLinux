// SPDX-License-Identifier: MIT
// Copyright (c) 2026 José González Divassón
#include "SambaSerial.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <setupapi.h>
#include <devguid.h>
#include <initguid.h>
#include <hidsdi.h>
#else
#include <cerrno>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace vc {

#ifdef _WIN32

static QString regReadString(HKEY key, const wchar_t *name) {
    wchar_t buf[256];
    DWORD sz = sizeof(buf);
    DWORD type = 0;
    if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &sz) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ)) {
        buf[(sizeof(buf) / sizeof(buf[0])) - 1] = L'\0';
        return QString::fromWCharArray(buf);
    }
    return {};
}

static bool hasWindowsHidNormalMode() {
    GUID hidGuid;
    HidD_GetHidGuid(&hidGuid);
    HDEVINFO info = SetupDiGetClassDevsW(&hidGuid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (info == INVALID_HANDLE_VALUE) return false;
    bool found = false;
    SP_DEVINFO_DATA devData{};
    devData.cbSize = sizeof(devData);
    for (DWORD i = 0; SetupDiEnumDeviceInfo(info, i, &devData); ++i) {
        wchar_t hwid[512]{};
        if (SetupDiGetDeviceRegistryPropertyW(info, &devData, SPDRP_HARDWAREID, nullptr,
                                              reinterpret_cast<PBYTE>(hwid), sizeof(hwid) - 2, nullptr)) {
            QString s = QString::fromWCharArray(hwid).toUpper();
            if (s.contains(QStringLiteral("VID_03F0")) && s.contains(QStringLiteral("PID_1341"))) {
                found = true;
                break;
            }
        }
    }
    SetupDiDestroyDeviceInfoList(info);
    return found;
}

SambaScanResult scanSambaPorts() {
    SambaScanResult res;
    res.normalModeDetected = hasWindowsHidNormalMode();

    HDEVINFO info = SetupDiGetClassDevsW(&GUID_DEVCLASS_PORTS, nullptr, nullptr, DIGCF_PRESENT);
    if (info == INVALID_HANDLE_VALUE) return res;

    SP_DEVINFO_DATA devData{};
    devData.cbSize = sizeof(devData);
    for (DWORD i = 0; SetupDiEnumDeviceInfo(info, i, &devData); ++i) {
        wchar_t hwid[512]{};
        if (!SetupDiGetDeviceRegistryPropertyW(info, &devData, SPDRP_HARDWAREID, nullptr,
                                               reinterpret_cast<PBYTE>(hwid), sizeof(hwid) - 2, nullptr))
            continue;
        QString hw = QString::fromWCharArray(hwid).toUpper();
        if (!hw.contains(QStringLiteral("VID_03EB")) || !hw.contains(QStringLiteral("PID_6124")))
            continue;

        HKEY hKey = SetupDiOpenDevRegKey(info, &devData, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        if (hKey == INVALID_HANDLE_VALUE) continue;
        QString portName = regReadString(hKey, L"PortName");
        RegCloseKey(hKey);
        if (portName.isEmpty()) continue;

        wchar_t desc[256]{};
        QString label = portName;
        if (SetupDiGetDeviceRegistryPropertyW(info, &devData, SPDRP_FRIENDLYNAME, nullptr,
                                              reinterpret_cast<PBYTE>(desc), sizeof(desc) - 2, nullptr)) {
            label = QString::fromWCharArray(desc);
        }
        res.sambaPorts.push_back({portName, label, false});
    }
    SetupDiDestroyDeviceInfoList(info);
    return res;
}

SambaSerialPort::~SambaSerialPort() { close(); }

bool SambaSerialPort::open(const QString &path, QString *error) {
    close();
    QString winPath = path.startsWith(QStringLiteral("\\\\.\\")) ? path : (QStringLiteral("\\\\.\\") + path);
    HANDLE h = CreateFileW(reinterpret_cast<LPCWSTR>(winPath.utf16()),
                           GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        if (error) {
            if (e == ERROR_ACCESS_DENIED || e == ERROR_SHARING_VIOLATION)
                *error = QStringLiteral("Port %1 is in use by another app. Close any other flasher app (such as 15CE Flasher or SAM-BA) and try again.").arg(path);
            else
                *error = QStringLiteral("Cannot open %1 (Windows error %2).").arg(path).arg(e);
        }
        return false;
    }

    DCB dcb{};
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(h, &dcb)) {
        CloseHandle(h);
        if (error) *error = QStringLiteral("Cannot read serial state for %1.").arg(path);
        return false;
    }
    dcb.BaudRate = CBR_115200;
    dcb.ByteSize = 8;
    dcb.Parity = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fBinary = TRUE;
    dcb.fParity = FALSE;
    dcb.fOutxCtsFlow = FALSE;
    dcb.fOutxDsrFlow = FALSE;
    dcb.fDtrControl = DTR_CONTROL_ENABLE;
    dcb.fRtsControl = RTS_CONTROL_ENABLE;
    dcb.fOutX = FALSE;
    dcb.fInX = FALSE;
    if (!SetCommState(h, &dcb)) {
        CloseHandle(h);
        if (error) *error = QStringLiteral("Cannot configure serial port %1.").arg(path);
        return false;
    }

    COMMTIMEOUTS to{};
    to.ReadIntervalTimeout = 20;
    to.ReadTotalTimeoutMultiplier = 0;
    to.ReadTotalTimeoutConstant = 2000;
    to.WriteTotalTimeoutMultiplier = 0;
    to.WriteTotalTimeoutConstant = 2000;
    SetCommTimeouts(h, &to);
    PurgeComm(h, PURGE_RXCLEAR | PURGE_TXCLEAR);

    handle_ = h;
    return true;
}

void SambaSerialPort::close() {
    if (handle_) {
        CloseHandle(static_cast<HANDLE>(handle_));
        handle_ = nullptr;
    }
}

bool SambaSerialPort::isOpen() const { return handle_ != nullptr; }

int SambaSerialPort::readBytes(uint8_t *buf, size_t len, uint32_t timeoutMs) {
    if (!handle_) return -1;
    HANDLE h = static_cast<HANDLE>(handle_);
    COMMTIMEOUTS to{};
    to.ReadIntervalTimeout = timeoutMs > 20 ? 20 : timeoutMs;
    to.ReadTotalTimeoutMultiplier = 0;
    to.ReadTotalTimeoutConstant = timeoutMs ? timeoutMs : 1;
    to.WriteTotalTimeoutMultiplier = 0;
    to.WriteTotalTimeoutConstant = 2000;
    SetCommTimeouts(h, &to);
    DWORD got = 0;
    if (!ReadFile(h, buf, static_cast<DWORD>(len), &got, nullptr)) return -1;
    return static_cast<int>(got);
}

int SambaSerialPort::writeBytes(const uint8_t *buf, size_t len, uint32_t timeoutMs) {
    if (!handle_) return -1;
    HANDLE h = static_cast<HANDLE>(handle_);
    COMMTIMEOUTS to{};
    GetCommTimeouts(h, &to);
    to.WriteTotalTimeoutMultiplier = 0;
    to.WriteTotalTimeoutConstant = timeoutMs ? timeoutMs : 2000;
    SetCommTimeouts(h, &to);
    DWORD sent = 0;
    if (!WriteFile(h, buf, static_cast<DWORD>(len), &sent, nullptr)) return -1;
    FlushFileBuffers(h);
    return static_cast<int>(sent);
}

void SambaSerialPort::flushInput() {
    if (handle_) PurgeComm(static_cast<HANDLE>(handle_), PURGE_RXCLEAR);
}

void SambaSerialPort::sleepMs(uint32_t ms) { Sleep(ms); }
uint64_t SambaSerialPort::nowMs() { return static_cast<uint64_t>(GetTickCount64()); }

AwakeGuard::AwakeGuard() { SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED); }
AwakeGuard::~AwakeGuard() { SetThreadExecutionState(ES_CONTINUOUS); }

#else /* Linux POSIX */

static QString readTrimmed(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    return QString::fromLatin1(f.readAll()).trimmed().toLower();
}

static bool findUsbIds(const QString &sysDevicePath, QString &vid, QString &pid) {
    QDir d(QFileInfo(sysDevicePath).canonicalFilePath());
    for (int i = 0; i < 6; ++i) {
        if (QFileInfo::exists(d.filePath(QStringLiteral("idVendor"))) &&
            QFileInfo::exists(d.filePath(QStringLiteral("idProduct")))) {
            vid = readTrimmed(d.filePath(QStringLiteral("idVendor")));
            pid = readTrimmed(d.filePath(QStringLiteral("idProduct")));
            return true;
        }
        if (!d.cdUp()) break;
    }
    return false;
}

static bool hasLinuxHidNormalMode() {
    QDir usbDir(QStringLiteral("/sys/bus/usb/devices"));
    for (const QString &entry : usbDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString base = usbDir.filePath(entry);
        if (readTrimmed(base + QStringLiteral("/idVendor")) == QStringLiteral("03f0") &&
            readTrimmed(base + QStringLiteral("/idProduct")) == QStringLiteral("1341")) {
            return true;
        }
    }
    return false;
}

SambaScanResult scanSambaPorts() {
    SambaScanResult res;
    res.normalModeDetected = hasLinuxHidNormalMode();

    QDir ttyDir(QStringLiteral("/sys/class/tty"));
    const QStringList entries = ttyDir.entryList(
        {QStringLiteral("ttyACM*"), QStringLiteral("ttyUSB*")}, QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &name : entries) {
        QString vid, pid;
        if (!findUsbIds(ttyDir.filePath(name + QStringLiteral("/device")), vid, pid)) continue;
        if (vid != QStringLiteral("03eb") || pid != QStringLiteral("6124")) continue;
        const QString devPath = QStringLiteral("/dev/") + name;
        const bool denied = (::access(devPath.toLocal8Bit().constData(), R_OK | W_OK) != 0);
        res.sambaPorts.push_back({devPath, devPath + QStringLiteral(" (ATSAM4LC2C SAM-BA)"), denied});
    }
    return res;
}

SambaSerialPort::~SambaSerialPort() { close(); }

bool SambaSerialPort::open(const QString &path, QString *error) {
    close();
    int fd = ::open(path.toLocal8Bit().constData(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
        if (error) *error = QStringLiteral("Cannot open %1: %2.").arg(path, QString::fromLocal8Bit(std::strerror(errno)));
        return false;
    }
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
        ::close(fd);
        if (error) *error = QStringLiteral("Port %1 is in use by another app. Close any other flasher app (such as VoyagerFlash or SAM-BA) and try again.").arg(path);
        return false;
    }
    ::ioctl(fd, TIOCEXCL);
    struct termios tio{};
    if (::tcgetattr(fd, &tio) != 0) {
        ::close(fd);
        if (error) *error = QStringLiteral("Cannot read serial settings for %1.").arg(path);
        return false;
    }
    ::cfmakeraw(&tio);
    tio.c_cflag |= (CLOCAL | CREAD);
    tio.c_cflag &= ~CRTSCTS;
    tio.c_cc[VMIN] = 0;
    tio.c_cc[VTIME] = 0;
    ::cfsetispeed(&tio, B115200);
    ::cfsetospeed(&tio, B115200);
    if (::tcsetattr(fd, TCSANOW, &tio) != 0) {
        ::close(fd);
        if (error) *error = QStringLiteral("Cannot configure serial port %1.").arg(path);
        return false;
    }
    int modem = TIOCM_DTR | TIOCM_RTS;
    ::ioctl(fd, TIOCMBIS, &modem);
    ::tcflush(fd, TCIOFLUSH);
    fd_ = fd;
    return true;
}

void SambaSerialPort::close() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

bool SambaSerialPort::isOpen() const { return fd_ >= 0; }

int SambaSerialPort::readBytes(uint8_t *buf, size_t len, uint32_t timeoutMs) {
    if (fd_ < 0) return -1;
    struct pollfd pfd{};
    pfd.fd = fd_;
    pfd.events = POLLIN;
    int prc = ::poll(&pfd, 1, static_cast<int>(timeoutMs));
    if (prc < 0) return (errno == EINTR) ? 0 : -1;
    if (prc == 0) return 0;
    if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) return -1;
    ssize_t n = ::read(fd_, buf, len);
    if (n < 0) return (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ? 0 : -1;
    return static_cast<int>(n);
}

int SambaSerialPort::writeBytes(const uint8_t *buf, size_t len, uint32_t timeoutMs) {
    if (fd_ < 0) return -1;
    size_t sent = 0;
    uint64_t deadline = nowMs() + (timeoutMs ? timeoutMs : 2000u);
    while (sent < len) {
        uint64_t now = nowMs();
        int rem = (now >= deadline) ? 0 : static_cast<int>(deadline - now);
        struct pollfd pfd{};
        pfd.fd = fd_;
        pfd.events = POLLOUT;
        int prc = ::poll(&pfd, 1, rem);
        if (prc < 0) { if (errno == EINTR) continue; return -1; }
        if (prc == 0) return 0; // timeout
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) return -1;
        ssize_t n = ::write(fd_, buf + sent, len - sent);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;
            return -1;
        }
        sent += static_cast<size_t>(n);
    }
    ::tcdrain(fd_);
    return static_cast<int>(sent);
}

void SambaSerialPort::flushInput() {
    if (fd_ >= 0) ::tcflush(fd_, TCIFLUSH);
}

void SambaSerialPort::sleepMs(uint32_t ms) {
    struct timespec ts{};
    ts.tv_sec = ms / 1000u;
    ts.tv_nsec = (ms % 1000u) * 1000000L;
    ::nanosleep(&ts, nullptr);
}

uint64_t SambaSerialPort::nowMs() {
    struct timespec ts{};
    ::clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000u + static_cast<uint64_t>(ts.tv_nsec / 1000000L);
}

AwakeGuard::AwakeGuard() = default;
AwakeGuard::~AwakeGuard() = default;

#endif /* _WIN32 */

int SambaSerialPort::sRead(void *ctx, uint8_t *buf, size_t len, uint32_t timeoutMs) {
    return static_cast<SambaSerialPort *>(ctx)->readBytes(buf, len, timeoutMs);
}
int SambaSerialPort::sWrite(void *ctx, const uint8_t *buf, size_t len, uint32_t timeoutMs) {
    return static_cast<SambaSerialPort *>(ctx)->writeBytes(buf, len, timeoutMs);
}
void SambaSerialPort::sFlush(void *ctx) {
    static_cast<SambaSerialPort *>(ctx)->flushInput();
}
void SambaSerialPort::sSleep(void *, uint32_t ms) { sleepMs(ms); }
uint64_t SambaSerialPort::sNow(void *) { return nowMs(); }

vc_flash_port SambaSerialPort::vtable() {
    vc_flash_port p{};
    p.ctx = this;
    p.read = sRead;
    p.write = sWrite;
    p.flush_input = sFlush;
    p.sleep_ms = sSleep;
    p.now_ms = sNow;
    return p;
}

} // namespace vc
