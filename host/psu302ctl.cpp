// psu302ctl: talk to the PSU channel - app/Protocol.hpp frames over a serial device (the DEBUG
// header, 115200 8N1) or a unix socket (uc_log_printer's duplex.0.sock over the probe).
//
//   psu302ctl <device|socket> status                 one Status
//   psu302ctl <device|socket> set <volts> <amps>     setpoints
//   psu302ctl <device|socket> on | off               the output relay
//   psu302ctl <device|socket> fan auto | <permille>
//   psu302ctl <device|socket> cal <vOut> <iOut> <vRead> <iRead> <vIn>   factors in ppm
//   psu302ctl <device|socket> store                  the calibration to flash (output off)
//   psu302ctl <device|socket> watch                  print every Status as it comes
#include "Frames.hpp"
#include "Transport.hpp"
#include "app/Protocol.hpp"

#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <poll.h>
#include <string_view>
#include <unistd.h>

namespace {

bool send(int                      fd,
          Protocol::Command const& c) {
    auto const frame = Host::frame(c);
    return !frame.empty()
        && ::write(fd, frame.data(), frame.size()) == static_cast<ssize_t>(frame.size());
}

// The next report within the timeout (ms; < 0 = for ever).
std::optional<Protocol::Report> receive(int                                  fd,
                                        Host::FrameReader<Protocol::Report>& in,
                                        int                                  timeoutMs) {
    auto const until = std::chrono::steady_clock::now() + std::chrono::milliseconds{timeoutMs};
    while(true) {
        if(auto r = in.next()) { return r; }
        int left = -1;
        if(timeoutMs >= 0) {
            left = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                      until - std::chrono::steady_clock::now())
                                      .count());
            if(left <= 0) { return std::nullopt; }
        }
        pollfd p{fd, POLLIN, 0};
        if(::poll(&p, 1, left) <= 0) { return std::nullopt; }
        std::byte  buf[256];
        auto const n = ::read(fd, buf, sizeof(buf));
        if(n <= 0) { return std::nullopt; }
        in.append(std::span<std::byte const>{buf, static_cast<std::size_t>(n)});
    }
}

void print(Protocol::Report const& r) {
    if(auto const* s = std::get_if<Protocol::Status>(&r)) {
        std::printf("out %s  %9.6f V  %8.6f A   set %9.6f V %8.6f A   in %6.3f V   heatsink ",
                    s->outputOn ? "ON " : "off",
                    s->measuredMicrovolts / 1e6,
                    s->measuredMicroamps / 1e6,
                    s->setMicrovolts / 1e6,
                    s->setMicroamps / 1e6,
                    s->inputMillivolts / 1e3);
        if(s->heatsinkCelsius == Protocol::Status::unknown) {
            std::printf("?");
        } else {
            std::printf("%d degC", s->heatsinkCelsius);
        }
        std::printf("   fan %u permille %u rpm   %s%s faults 0x%02x\n",
                    s->fanPermille,
                    s->fanRpm,
                    s->constantCurrent ? "CC " : "",
                    s->constantVoltage ? "CV " : "",
                    s->faults);
    } else if(auto const* c = std::get_if<Protocol::CalibrationReport>(&r)) {
        std::printf("calibration (ppm): vOut %d iOut %d vRead %d iRead %d vIn %d, %s\n",
                    c->cal.vOutPpm,
                    c->cal.iOutPpm,
                    c->cal.vReadPpm,
                    c->cal.iReadPpm,
                    c->cal.vInPpm,
                    c->stored ? "stored" : "not stored");
    } else if(auto const* a = std::get_if<Protocol::Ack>(&r)) {
        constexpr char const* names[] = {"ok", "refused", "flash error", "bad value"};
        std::printf("%s\n", names[static_cast<unsigned>(a->code)]);
    }
}

std::int32_t micro(char const* s) {
    return static_cast<std::int32_t>(std::llround(std::strtod(s, nullptr) * 1e6));
}

int usage() {
    std::fprintf(
      stderr,
      "usage: psu302ctl <device|socket> status | set <V> <A> | on | off | fan auto|<permille>"
      " | cal <vOut> <iOut> <vRead> <iRead> <vIn> (ppm) | store | watch\n");
    return 2;
}

}   // namespace

int main(int    argc,
         char** argv) {
    if(argc < 3) { return usage(); }
    int const fd = Host::openLink(argv[1]).fd;
    if(fd < 0) {
        std::fprintf(stderr, "cannot open %s: %s\n", argv[1], std::strerror(errno));
        return 1;
    }
    std::string_view const              cmd{argv[2]};
    Host::FrameReader<Protocol::Report> in;
    std::optional<Protocol::Command>    c;
    if(cmd == "status") {
        c = Protocol::Get{};
    } else if(cmd == "set" && argc == 5) {
        c = Protocol::SetOutput{micro(argv[3]), micro(argv[4])};
    } else if(cmd == "on" || cmd == "off") {
        c = Protocol::SetEnabled{cmd == "on"};
    } else if(cmd == "fan" && argc == 4) {
        c = Protocol::SetFan{std::string_view{argv[3]} == "auto"
                               ? Protocol::SetFan::automatic
                               : static_cast<std::int16_t>(std::atoi(argv[3]))};
    } else if(cmd == "cal" && argc == 8) {
        c = Protocol::SetCalibration{
          {std::atoi(argv[3]),
           std::atoi(argv[4]),
           std::atoi(argv[5]),
           std::atoi(argv[6]),
           std::atoi(argv[7])}
        };
    } else if(cmd == "store") {
        c = Protocol::StoreCalibration{};
    } else if(cmd == "watch") {
        while(auto r = receive(fd, in, -1)) { print(*r); }
        return 0;
    } else {
        return usage();
    }
    if(!send(fd, *c)) {
        std::fprintf(stderr, "write failed\n");
        return 1;
    }
    // the answer: skip unasked status reports until the one that answers (store takes up to 2 s)
    for(int n = 0; n < 10; ++n) {
        auto r = receive(fd, in, 3000);
        if(!r) {
            std::fprintf(stderr, "no answer\n");
            return 1;
        }
        bool const isStatus = std::holds_alternative<Protocol::Status>(*r);
        if(cmd == "status" ? isStatus : !isStatus) {
            print(*r);
            return 0;
        }
    }
    std::fprintf(stderr, "no answer\n");
    return 1;
}
