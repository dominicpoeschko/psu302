#pragma once
// The two ways to the board, as a file descriptor: the DEBUG header's UART (a serial device,
// 115200 8N1) or uc_log_printer's duplex socket for the "control" channel
// (<build>/rtt_log/<target>/duplex.0.sock, over the probe). Shared by psu302ctl and psu302_tui.
#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <termios.h>
#include <unistd.h>

namespace Host {

/// What opening a path came to: the descriptor, or why there is none - a path that is not there
/// (no printer ran yet, the adapter unplugged) or one that is there but did not open (a socket left
/// behind by a printer that is gone, a device somebody else holds).
struct Opened {
    enum class Why { ok, missing, refused };
    int fd{-1};
    Why why{Why::missing};
};

inline Opened openSerial(std::string const& path) {
    int const fd = ::open(path.c_str(), O_RDWR | O_NOCTTY | O_CLOEXEC);
    if(fd < 0) { return {-1, errno == ENOENT ? Opened::Why::missing : Opened::Why::refused}; }
    termios t{};
    if(::tcgetattr(fd, &t) != 0) {
        ::close(fd);
        return {-1, Opened::Why::refused};
    }
    ::cfmakeraw(&t);
    ::cfsetispeed(&t, B115200);
    ::cfsetospeed(&t, B115200);
    t.c_cflag |= CLOCAL | CREAD;
    ::tcsetattr(fd, TCSANOW, &t);
    return {fd, Opened::Why::ok};
}

inline Opened openSocket(std::string const& path) {
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if(path.size() >= sizeof(address.sun_path)) { return {-1, Opened::Why::refused}; }
    std::copy(path.begin(), path.end(), address.sun_path);
    int const fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if(fd < 0) { return {-1, Opened::Why::refused}; }
    if(::connect(fd, reinterpret_cast<sockaddr const*>(&address), sizeof(address)) == 0) {
        return {fd, Opened::Why::ok};
    }
    ::close(fd);
    return {-1, Opened::Why::refused};
}

/// A socket is connected to, anything else is opened as a serial device.
inline Opened openLink(std::string const& path) {
    struct stat st{};
    if(::stat(path.c_str(), &st) != 0) { return {-1, Opened::Why::missing}; }
    return S_ISSOCK(st.st_mode) ? openSocket(path) : openSerial(path);
}

}   // namespace Host
