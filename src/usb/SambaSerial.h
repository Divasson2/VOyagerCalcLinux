// SPDX-License-Identifier: MIT
// Copyright (c) 2026 José González Divassón
//
// SambaSerial.h - native OS serial port discovery & vc_flash_port implementation (Linux termios+sysfs, Windows Win32+SetupAPI).
// Zero external dependencies (no QtSerialPort, no Python).
#pragma once

#include "vc_flash.h"
#include <QString>
#include <QVector>

namespace vc {

struct SambaPortInfo {
    QString path;            // e.g. "/dev/ttyACM0" or "COM5"
    QString label;           // human-friendly description
    bool permissionDenied = false;
};

struct SambaScanResult {
    QVector<SambaPortInfo> sambaPorts; // 03EB:6124 programming mode
    bool normalModeDetected = false;   // 03F0:1341 normal calculator HID mode
};

/// Scan USB ports for ATSAM4LC2C SAM-BA programming mode (03EB:6124) and normal HID mode (03F0:1341).
SambaScanResult scanSambaPorts();

/// Native serial port implementing vc_flash_port vtable.
class SambaSerialPort {
public:
    SambaSerialPort() = default;
    ~SambaSerialPort();
    SambaSerialPort(const SambaSerialPort &) = delete;
    SambaSerialPort &operator=(const SambaSerialPort &) = delete;

    bool open(const QString &path, QString *error = nullptr);
    void close();
    bool isOpen() const;

    vc_flash_port vtable();

private:
    int readBytes(uint8_t *buf, size_t len, uint32_t timeoutMs);
    int writeBytes(const uint8_t *buf, size_t len, uint32_t timeoutMs);
    void flushInput();
    static void sleepMs(uint32_t ms);
    static uint64_t nowMs();

    static int sRead(void *ctx, uint8_t *buf, size_t len, uint32_t timeoutMs);
    static int sWrite(void *ctx, const uint8_t *buf, size_t len, uint32_t timeoutMs);
    static void sFlush(void *ctx);
    static void sSleep(void *ctx, uint32_t ms);
    static uint64_t sNow(void *ctx);

#ifdef _WIN32
    void *handle_ = nullptr; // HANDLE
#else
    int fd_ = -1;
#endif
};

/// RAII guard preventing system sleep while actively writing firmware.
class AwakeGuard {
public:
    AwakeGuard();
    ~AwakeGuard();
    AwakeGuard(const AwakeGuard &) = delete;
    AwakeGuard &operator=(const AwakeGuard &) = delete;
};

} // namespace vc
