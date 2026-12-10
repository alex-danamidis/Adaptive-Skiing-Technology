#include "haptic_link.h"

#include <cerrno>
#include <chrono>
#include <iostream>
#include <system_error>
#include <thread>

#ifdef _WIN32
  #include <windows.h>
#else
  #include <fcntl.h>
  #include <termios.h>
  #include <unistd.h>
#endif

static std::error_code lastSerialError() {
#ifdef _WIN32
    return {static_cast<int>(GetLastError()), std::system_category()};
#else
    return {errno, std::generic_category()};
#endif
}

static const char* commandName(Command cmd) {
    switch (cmd) {
        case Command::LEFT:  return "LEFT";
        case Command::RIGHT: return "RIGHT";
        case Command::STOP:  return "STOP";
        case Command::GO:    return "START(go)";
        default:             return "INVALID";
    }
}

bool HapticLink::open(const std::string& port, [[maybe_unused]] bool nonblocking,
                      bool streaming) {
    close();
    const auto reportFailure = [&](const char* operation) {
        const auto error = lastSerialError();
        std::cerr << "[haptic] could not " << operation << " serial port '" << port << "': "
                  << error.message() << " (OS error " << error.value() << ")\n";
    };
#ifdef _WIN32
    std::string path = port;
    if (path.rfind("\\\\.\\", 0) != 0) path = "\\\\.\\" + path;
    HANDLE h = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        reportFailure("open");
        return false;
    }
    DCB dcb = {};
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(h, &dcb)) {
        reportFailure("read settings for");
        CloseHandle(h);
        return false;
    }
    dcb.BaudRate = CBR_115200;
    dcb.ByteSize = 8;
    dcb.Parity   = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fBinary = TRUE;
    dcb.fParity = FALSE;
    dcb.fOutX = FALSE;
    dcb.fInX = FALSE;
    dcb.fOutxCtsFlow = FALSE;
    dcb.fOutxDsrFlow = FALSE;
    if (streaming) dcb.fDtrControl = DTR_CONTROL_ENABLE;
    if (!SetCommState(h, &dcb)) {
        reportFailure("set serial settings for");
        CloseHandle(h);
        return false;
    }
    COMMTIMEOUTS to = {};
    to.ReadIntervalTimeout = streaming ? MAXDWORD : 0;
    to.WriteTotalTimeoutConstant = streaming ? 20 : 200;
    if (!SetCommTimeouts(h, &to)) {
        reportFailure("set serial timeouts for");
        CloseHandle(h);
        return false;
    }
    handle_ = reinterpret_cast<intptr_t>(h);
#else
    const int flags = O_RDWR | O_NOCTTY | ((nonblocking || streaming) ? O_NONBLOCK : 0);
    int fd = ::open(port.c_str(), flags);
    if (fd < 0) {
        reportFailure("open");
        return false;
    }
    termios tty = {};
    if (tcgetattr(fd, &tty) != 0) {
        reportFailure("read settings for");
        ::close(fd);
        return false;
    }
    cfmakeraw(&tty);
    tty.c_cflag |= (CLOCAL | CREAD);
    tty.c_cflag &= ~(CSTOPB | PARENB);
#ifdef CRTSCTS
    tty.c_cflag &= ~CRTSCTS;
#endif
    tty.c_iflag &= ~(IXON | IXOFF | IXANY);
    if (streaming) {
        tty.c_cc[VMIN] = 1;
        tty.c_cc[VTIME] = 0;
    }
    if (cfsetispeed(&tty, B115200) != 0 || cfsetospeed(&tty, B115200) != 0 ||
        tcsetattr(fd, TCSANOW, &tty) != 0) {
        reportFailure("set serial settings for");
        ::close(fd);
        return false;
    }
    handle_ = fd;
#endif
    // Opening some USB serial ports can reset the board.
    std::this_thread::sleep_for(std::chrono::seconds(2));
    std::cout << "[haptic] connected to " << port << "\n";
    return true;
}

int HapticLink::readBytes(std::uint8_t* data, std::size_t count) {
#ifdef _WIN32
    DWORD received = 0;
    if (!ReadFile(reinterpret_cast<HANDLE>(handle_), data, static_cast<DWORD>(count), &received, nullptr)) return -1;
    return static_cast<int>(received);
#else
    const auto received = ::read(handle_, data, count);
    if (received < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
    return static_cast<int>(received);
#endif
}

int HapticLink::writeRaw(const std::uint8_t* data, std::size_t count) {
#ifdef _WIN32
    DWORD written = 0;
    if (!WriteFile(reinterpret_cast<HANDLE>(handle_), data, static_cast<DWORD>(count), &written, nullptr)) return -1;
    return static_cast<int>(written);
#else
    return static_cast<int>(::write(handle_, data, count));
#endif
}

int HapticLink::writeBytes(const std::uint8_t* data, std::size_t count) {
    const auto written = writeRaw(data, count);
#ifndef _WIN32
    if (written < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
#endif
    return written;
}

void HapticLink::close() {
    if (handle_ == kInvalid) return;
#ifdef _WIN32
    CloseHandle(reinterpret_cast<HANDLE>(handle_));
#else
    ::close(static_cast<int>(handle_));
#endif
    handle_ = kInvalid;
}

HapticLink::SendResult HapticLink::send(Command cmd, bool showCooldown) {
    const char byte = commandToByte(cmd);
    if (byte == 0) return SendResult::Failed;

    const auto now = std::chrono::steady_clock::now();
    if (has_last_ && waitsForCooldown(cmd)) {
        if (now - last_sent_ < std::chrono::milliseconds(cooldown_ms_)) {
            if (showCooldown) {
                std::cout << "[haptic] " << commandName(cmd) << " suppressed (cooldown)\n";
            }
            return SendResult::Suppressed;
        }
    }

    if (!isOpen()) {
        std::cout << "[haptic] (dry run) " << commandName(cmd) << " -> '" << byte << "'\n";
    } else {
        const auto wireByte = static_cast<std::uint8_t>(byte);
        const auto written = writeRaw(&wireByte, 1);
        // A short write does not necessarily set an OS error.
        if (written < 0) {
            const auto error = lastSerialError();
            std::cerr << "[haptic] serial write failed for " << commandName(cmd) << ": "
                      << error.message() << " (OS error " << error.value() << ")\n";
            return SendResult::Failed;
        }
        if (written != 1) {
            std::cerr << "[haptic] serial write failed for " << commandName(cmd)
                      << ": wrote " << written << " of 1 byte\n";
            return SendResult::Failed;
        }
        std::cout << "[haptic] sent " << commandName(cmd) << " -> '" << byte << "'\n";
    }
    // A successful STOP starts a new cooldown even though it bypasses the check.
    has_last_ = true;
    last_sent_ = now;
    return SendResult::Success;
}
