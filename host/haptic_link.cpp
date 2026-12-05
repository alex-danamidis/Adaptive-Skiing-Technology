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

char commandToByte(Command cmd) {
    switch (cmd) {
        case Command::LEFT:  return '1';
        case Command::RIGHT: return '2';
        case Command::STOP:  return '3';
        case Command::GO:    return '4';
        default:             return 0;
    }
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

bool HapticLink::open(const std::string& port, [[maybe_unused]] bool nonblocking) {
    close();
#ifdef _WIN32
    const auto reportFailure = [&](const char* operation) {
        const auto code = GetLastError();
        const std::error_code error(static_cast<int>(code), std::system_category());
        std::cerr << "[haptic] could not " << operation << " " << port << ": " << error.message() << '\n';
    };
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
    if (!SetCommState(h, &dcb)) {
        reportFailure("set serial settings for");
        CloseHandle(h);
        return false;
    }
    COMMTIMEOUTS to = {};
    to.WriteTotalTimeoutConstant = 200;
    if (!SetCommTimeouts(h, &to)) {
        reportFailure("set serial timeouts for");
        CloseHandle(h);
        return false;
    }
    handle_ = reinterpret_cast<intptr_t>(h);
#else
    const auto reportFailure = [&](const char* operation) {
        const std::error_code error(errno, std::generic_category());
        std::cerr << "[haptic] could not " << operation << " " << port << ": " << error.message() << '\n';
    };
    const int flags = O_RDWR | O_NOCTTY | (nonblocking ? O_NONBLOCK : 0);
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
    if (cfsetispeed(&tty, B115200) != 0 || cfsetospeed(&tty, B115200) != 0 ||
        tcsetattr(fd, TCSANOW, &tty) != 0) {
        reportFailure("set serial settings for");
        ::close(fd);
        return false;
    }
    handle_ = fd;
#endif
    std::this_thread::sleep_for(std::chrono::seconds(2));
    std::cout << "[haptic] connected to " << port << "\n";
    return true;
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
    if (has_last_ && cmd != Command::STOP) {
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
        bool ok;
#ifdef _WIN32
        DWORD written = 0;
        ok = WriteFile(reinterpret_cast<HANDLE>(handle_), &byte, 1, &written, nullptr) && written == 1;
#else
        ok = ::write(static_cast<int>(handle_), &byte, 1) == 1;
#endif
        if (!ok) {
            std::cerr << "[haptic] serial write failed for " << commandName(cmd) << '\n';
            return SendResult::Failed;
        }
        std::cout << "[haptic] sent " << commandName(cmd) << " -> '" << byte << "'\n";
    }
    // A successful STOP starts a new cooldown even though it bypasses the check.
    has_last_ = true;
    last_sent_ = now;
    return SendResult::Success;
}
