// psu302_fake: a stand-in for the board on a unix socket, for testing psu302_tui (and psu302ctl)
// without hardware. It is the firmware's App::Controller, built for the host, behind a socket that
// behaves like uc_log_printer's duplex.0.sock: commands in, a Status a second and the replies out -
// the same loop as src/main.cpp's serve(). The hardware around it is a simulation: the output into a
// resistive load (CV until the current limit, then CC), a 24 V input, a heatsink that warms with
// what the pass stage burns, a fan that turns with its duty.
//
//   psu302_fake <socket> [load=OHMS (10)] [period=MS (1000)] [input=VOLTS (24)]
//
// SIGUSR1 halts the "board" (no Status, commands unanswered - as a board stopped by the probe
// while the printer stays) and lets it run again; SIGUSR2 resets it (a new Controller: output off,
// the default calibration, no reading for the first second). One client at a time, as the printer.
#include "Frames.hpp"
#include "app/Controller.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <poll.h>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
using Controller = App::Controller<Clock::time_point>;

std::sig_atomic_t volatile haltToggles = 0;
std::sig_atomic_t volatile resets      = 0;
std::sig_atomic_t volatile quit        = 0;

/// The analog side of the channel, as main.cpp would measure it.
struct Plant {
    std::int64_t loadMilliohm{10'000};
    std::int64_t inputMillivolts{24'000};
    double       heatsink{25.0};

    struct Out {
        std::int64_t uV, uA;
        bool         cc, cv;
    };

    [[nodiscard]] Out output(Protocol::Status const& s) const {
        if(!s.outputOn) { return {0, 0, false, false}; }
        // the voltage loop, until the load wants more than the current limit allows
        std::int64_t const uV
          = std::min<std::int64_t>(s.setMicrovolts, inputMillivolts * 1000 - 2'000'000);
        std::int64_t const want = uV * 1000 / loadMilliohm;
        if(want <= s.setMicroamps) { return {uV, want, false, true}; }
        return {s.setMicroamps * loadMilliohm / 1000, s.setMicroamps, true, false};
    }
};

/// The ADC's 28-bit count for a measured value: the inverse of Scaling::measuredMicrovolts.
std::int32_t voltageRaw(std::int64_t                     uV,
                        App::Scaling::Calibration const& c) {
    using namespace App::Scaling;
    return static_cast<std::int32_t>(
      roundDiv(uV * voltPerCountDen * c.vReadPpm, voltPerCountNum * 1'000'000));
}

std::int32_t currentRaw(std::int64_t                     uA,
                        App::Scaling::Calibration const& c) {
    using namespace App::Scaling;
    return static_cast<std::int32_t>(
      roundDiv(uA * ampPerCountDen * c.iReadPpm, ampPerCountNum * 1'000'000));
}

std::uint32_t inputCounts(std::int64_t                     mV,
                          App::Scaling::Calibration const& c) {
    // the inverse of Scaling::inputMillivolts
    return static_cast<std::uint32_t>(mV * 4096 * 4'700 * 1'000'000
                                      / (3'300LL * 104'700 * c.vInPpm));
}

int listenOn(std::string const& path) {
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if(path.size() >= sizeof(address.sun_path)) { return -1; }
    std::memcpy(address.sun_path, path.data(), path.size());
    ::unlink(path.c_str());
    int const fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if(fd < 0 || ::bind(fd, reinterpret_cast<sockaddr const*>(&address), sizeof(address)) != 0
       || ::listen(fd, 4) != 0)
    {
        return -1;
    }
    return fd;
}

bool sendReport(int                     fd,
                Protocol::Report const& r) {
    std::vector<std::byte> frame;
    if(!Protocol::Packager::pack(frame, r)) { return false; }
    return ::send(fd, frame.data(), frame.size(), MSG_NOSIGNAL)
        == static_cast<ssize_t>(frame.size());
}

}   // namespace

int main(int    argc,
         char** argv) {
    if(argc < 2) {
        std::fprintf(stderr, "usage: psu302_fake <socket> [load=OHMS] [period=MS] [input=VOLTS]\n");
        return 2;
    }
    std::string const path{argv[1]};
    Plant             plant;
    auto              period = 1000ms;
    for(int i = 2; i < argc; ++i) {
        std::string_view const arg{argv[i]};
        if(arg.starts_with("load=")) {
            plant.loadMilliohm = std::llround(std::atof(arg.substr(5).data()) * 1000);
        } else if(arg.starts_with("period=")) {
            period = std::chrono::milliseconds{std::atoi(arg.substr(7).data())};
        } else if(arg.starts_with("input=")) {
            plant.inputMillivolts = std::llround(std::atof(arg.substr(6).data()) * 1000);
        } else {
            std::fprintf(stderr, "unknown: %s\n", argv[i]);
            return 2;
        }
    }
    std::signal(SIGUSR1, [](int) { haltToggles = haltToggles + 1; });
    std::signal(SIGUSR2, [](int) { resets = resets + 1; });
    std::signal(SIGTERM, [](int) { quit = 1; });
    std::signal(SIGINT, [](int) { quit = 1; });

    if(path.size() >= sizeof(sockaddr_un::sun_path)) {
        std::fprintf(stderr,
                     "%s: longer than a unix socket path may be (%zu bytes)\n",
                     path.c_str(),
                     sizeof(sockaddr_un::sun_path) - 1);
        return 1;
    }
    int const listener = listenOn(path);
    if(listener < 0) {
        std::fprintf(stderr, "cannot listen on %s: %s\n", path.c_str(), std::strerror(errno));
        return 1;
    }
    std::printf("psu302_fake on %s\n", path.c_str());
    std::fflush(stdout);

    auto                                 now = Clock::now();
    std::optional<Controller>            controller{std::in_place, now};
    int                                  client = -1;
    Host::FrameReader<Protocol::Command> reader;
    bool                                 halted      = false;
    int                                  seenToggles = 0;
    int                                  seenResets  = 0;
    auto                                 nextSample  = now;
    auto nextSecond = now + 1s;   // the first reading a second after "boot"
    auto nextStatus = now + period;

    while(quit == 0) {
        pollfd fds[2]{
          {listener, POLLIN, 0},
          {  client, POLLIN, 0}
        };
        ::poll(fds, client >= 0 ? 2 : 1, 10);
        now = Clock::now();

        if(haltToggles != seenToggles) {
            seenToggles = haltToggles;
            halted      = !halted;
            std::printf("%s\n", halted ? "halted" : "running");
            std::fflush(stdout);
        }
        if(resets != seenResets) {
            seenResets = resets;
            controller.emplace(now);
            nextSecond = now + 1s;
            std::printf("reset\n");
            std::fflush(stdout);
        }

        if((fds[0].revents & POLLIN) != 0) {
            int const fd = ::accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
            if(client < 0) {
                client = fd;
                reader.clear();
            } else if(fd >= 0) {
                ::close(fd);   // one at a time
            }
        }
        if(client >= 0 && (fds[1].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            std::byte  chunk[256];
            auto const n = ::recv(client, chunk, sizeof(chunk), 0);
            if(n <= 0) {
                ::close(client);
                client = -1;
            } else if(!halted) {
                reader.append(std::span<std::byte const>{chunk, static_cast<std::size_t>(n)});
            }
        }
        if(halted) { continue; }

        // main.cpp's serve()
        while(auto command = reader.next()) {
            auto effect = controller->handle(*command, now);
            if(effect.storeCalibration) { effect.reply = controller->stored(true); }
            if(effect.reply && client >= 0) { sendReport(client, *effect.reply); }
        }

        auto const status = controller->status();
        auto const out    = plant.output(status);
        if(now >= nextSample) {
            nextSample = now + 160ms;   // the LTC2401's conversion time
            controller->voltageSample(voltageRaw(out.uV, controller->calibration()), now);
            controller->currentSample(currentRaw(out.uA, controller->calibration()), now);
            controller->regulation(out.cc, out.cv);
        }
        if(now >= nextSecond) {
            nextSecond = now + 1s;
            // 1.5 K/W to the air, a time constant of some ten seconds
            double const watts = static_cast<double>(plant.inputMillivolts * 1000 - out.uV)
                               * static_cast<double>(out.uA) * 1e-12;
            plant.heatsink += (25.0 + 1.5 * watts - plant.heatsink) * 0.1;
            controller->temperature(static_cast<std::int16_t>(std::lround(plant.heatsink)), now);
            controller->inputCounts(inputCounts(plant.inputMillivolts, controller->calibration()));
            controller->inputSample(inputCounts(plant.inputMillivolts, controller->calibration()));
            controller->fanRpm(static_cast<std::uint16_t>(controller->fanPermille() * 3));
        }
        controller->update(now);
        if(now >= nextStatus) {
            nextStatus = now + period;
            if(client >= 0) { sendReport(client, controller->status()); }
        }
    }
    if(client >= 0) { ::close(client); }
    ::close(listener);
    ::unlink(path.c_str());
    return 0;
}
