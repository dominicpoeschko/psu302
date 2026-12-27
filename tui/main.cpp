// The PSU channel's remote control, on RTXUI (https://github.com/ArthurSonzogni/RTXUI): speaks
// app/Protocol.hpp to the socket uc_log_printer opens for the firmware's "control" duplex channel
// (over the probe), or to the DEBUG header's UART. By default that is the duplex.0.sock of whichever
// psu302_* printer runs in this tree (build/rtt_log/psu302_<variant>/duplex.0.sock, `just log
// psu302`; $PSU302_RTT_LOG_DIR moves it).
//
//   psu302_tui                                   this tree's running psu302 printer
//   psu302_tui <path/to/duplex.0.sock | /dev/ttyUSB0>
//   psu302_tui --dump [on|off|get|store|set=V,A|volts=V|amps=A|fan=auto|N|cal=a,b,c,d,e ...]
//                     [seconds=N] [until=REGEX ...] [socket=PATH]
//   psu302_tui --render [socket=PATH] [WxH] [until=REGEX | keys=TEXT | click=TEXT ...]
//                                                the screen once, as text, after those steps
//
// Keys: o output on, x or the space bar output off; v / i the voltage / current setpoint (the
// other one stays), f the fan (auto or per mille), k the calibration factors (five ppm values),
// S S writes the calibration to flash (refused while the output is on), g asks for a Status, q quits.
// An entry takes digits until Enter sends it; Esc cancels. The buttons do the same with the mouse;
// Tab or the arrows move the focus between them, Enter presses the focused one.
//
// The board is the truth: everything shown is the last Status it sent (one a second, unasked). The
// link comes back by itself - a printer restarted, a board reset or reflashed: nothing to press.

#include "Frames.hpp"
#include "Model.hpp"
#include "Transport.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <poll.h>
#include <regex>
#include <rtxui/rtxui.hpp>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {

using namespace std::chrono_literals;

/// Where this tree's printers put their sockets (tui/CMakeLists.txt); $PSU302_RTT_LOG_DIR for
/// another tree (and the end-to-end test).
std::string rttLogDir() {
    char const* dir = std::getenv("PSU302_RTT_LOG_DIR");
    return dir != nullptr && *dir != 0 ? dir : TUI_RTT_LOG_DIR;
}

/// No Status for this long while connected: ask for one (the board may have reset, or the unasked
/// one was dropped because the last reply had not left yet - Link.hpp).
// A Get every second: it keeps the board's link timeout (5 s, psu302 main.cpp) from switching the output off while
// the TUI is open but idle, and it asks again when a Status went missing.
constexpr auto askAfter = 1s;

/// The link to the board: opens, reads and reopens on its own; keeps the Model.
class Link {
public:
    Link(std::string                                  path,
         std::function<void(Protocol::Report const&)> onReport,
         std::function<void()>                        onChange)
      : path_{std::move(path)}
      , onReport_{std::move(onReport)}
      , onChange_{std::move(onChange)}
      , thread_{[this] { run(); }} {}

    Link(Link const&)            = delete;
    Link& operator=(Link const&) = delete;

    ~Link() {
        stop_ = true;
        thread_.join();
    }

    struct Snapshot {
        Tui::Model     model;
        Tui::LinkState state;
        std::string    where;
    };

    [[nodiscard]] Snapshot snapshot() const {
        std::lock_guard const lock{mutex_};
        return {model_, model_.link(notOpen_, Tui::Clock::now()), where_};
    }

    /// False when there is no connection to send it on.
    bool send(Protocol::Command const& command) {
        auto const            frame = Host::frame(command);
        std::lock_guard const lock{mutex_};
        if(fd_ < 0 || frame.empty()) { return false; }
        // send() for the socket (no SIGPIPE when the printer has just gone), write() for a tty
        auto n = ::send(fd_, frame.data(), frame.size(), MSG_NOSIGNAL);
        if(n < 0 && errno == ENOTSOCK) { n = ::write(fd_, frame.data(), frame.size()); }
        return n == static_cast<ssize_t>(frame.size());
    }

    /// What is tried when no path was given: every psu302_* printer of this tree.
    [[nodiscard]] std::string pattern() const {
        return path_.empty() ? rttLogDir() + "/psu302_*/duplex.0.sock" : path_;
    }

private:
    /// A path given is opened as it is; none: the first psu302_* printer of this tree that
    /// accepts. Missing if there is no such socket at all, refused if none accepts.
    [[nodiscard]] std::pair<Host::Opened,
                            std::string>
    open() const {
        if(!path_.empty()) { return {Host::openLink(path_), path_}; }
        std::vector<std::filesystem::path> candidates;
        std::error_code                    ec;
        for(auto const& target : std::filesystem::directory_iterator{rttLogDir(), ec}) {
            if(target.path().filename().string().starts_with("psu302_")) {
                candidates.push_back(target.path() / "duplex.0.sock");
            }
        }
        std::ranges::sort(candidates);
        Host::Opened result{};
        for(auto const& candidate : candidates) {
            auto const opened = Host::openLink(candidate.string());
            if(opened.why == Host::Opened::Why::ok) { return {opened, candidate.string()}; }
            if(opened.why == Host::Opened::Why::refused) { result.why = opened.why; }
        }
        return {result, pattern()};
    }

    void changed(std::optional<Tui::LinkState> notOpen,
                 std::string                   where) {
        bool differs = false;
        {
            std::lock_guard const lock{mutex_};
            differs  = notOpen_ != notOpen || where_ != where;
            notOpen_ = notOpen;
            where_   = std::move(where);
        }
        if(differs) { onChange_(); }
    }

    void run() {
        while(!stop_) {
            auto const [opened, where] = open();
            if(opened.why != Host::Opened::Why::ok) {
                changed(opened.why == Host::Opened::Why::missing ? Tui::LinkState::missing
                                                                 : Tui::LinkState::refused,
                        where);
                std::this_thread::sleep_for(500ms);
                continue;
            }
            {
                std::lock_guard const lock{mutex_};
                fd_ = opened.fd;
                model_.connected(Tui::Clock::now());
            }
            changed(std::nullopt, where);
            serve(opened.fd);
            {
                std::lock_guard const lock{mutex_};
                ::close(fd_);
                fd_ = -1;
                model_.forget();
            }
            changed(Tui::LinkState::refused, where);
            if(!stop_) { std::this_thread::sleep_for(500ms); }
        }
    }

    /// Reads until the other end goes away (or stop_).
    void serve(int fd) {
        Host::FrameReader<Protocol::Report> reader;
        auto                                asked = Tui::Clock::now();
        static_cast<void>(send(Protocol::Get{}));
        while(!stop_) {
            pollfd     p{fd, POLLIN, 0};
            auto const ready = ::poll(&p, 1, 250);
            if(ready < 0) { return; }
            if(ready > 0) {
                std::byte  chunk[256];
                auto const n = ::read(fd, chunk, sizeof(chunk));
                if(n <= 0) { return; }
                reader.append(std::span<std::byte const>{chunk, static_cast<std::size_t>(n)});
                while(auto report = reader.next()) {
                    {
                        std::lock_guard const lock{mutex_};
                        model_.apply(*report, Tui::Clock::now());
                    }
                    onReport_(*report);
                }
            }
            auto const now = Tui::Clock::now();
            bool       ask = false;
            {
                std::lock_guard const lock{mutex_};
                ask = now - asked >= askAfter;
            }
            if(ask) {
                asked = now;
                static_cast<void>(send(Protocol::Get{}));
            }
            onChange_();   // the ages on the screen, silent after Silence
        }
    }

    std::string                                  path_;
    std::function<void(Protocol::Report const&)> onReport_;
    std::function<void()>                        onChange_;
    mutable std::mutex                           mutex_;
    Tui::Model                                   model_;
    std::optional<Tui::LinkState>                notOpen_{Tui::LinkState::missing};
    std::string                                  where_;
    int                                          fd_{-1};
    std::atomic<bool>                            stop_{false};
    std::thread                                  thread_;
};

std::string linkText(Link::Snapshot const& s) {
    switch(s.state) {
    case Tui::LinkState::missing:
        return "no socket at " + s.where + " - is `just log psu302` running?";
    case Tui::LinkState::refused:
        return s.where + " is there, but nobody answers - the printer has gone; retrying";
    case Tui::LinkState::waiting: return "connected to " + s.where + ", waiting for a Status";
    case Tui::LinkState::silent:
        return "connected to " + s.where
             + ", but the board is silent - halted, resetting, or not running psu302?";
    case Tui::LinkState::live: return "live: " + s.where;
    }
    return "?";
}

/// `--dump ...`: no screen. Connects, sends the commands in order, prints every report and every
/// change of the link for N seconds (2) - for scripts. 1 if it never connected or no report came.
///
/// `until=REGEX` (extended, as grep -E; may be given more than once): ends the dump at the line that matches the last
/// of them, each matched by a line after the one that matched the one before, counted from when the last command is
/// sent (a line before it is the old state). Then nothing waits on the clock: the connect, the first Status and the lines
/// wait as long as they take - the caller (a test with its own time limit) said what it waits for. With `seconds=` too,
/// the dump also ends after that long: exit 3 if the lines have not all come.
int dump(int    argc,
         char** argv) {
    std::string              path;
    std::optional<int>       seconds;
    std::vector<std::string> commands;
    std::vector<std::regex>  untilLines;
    for(int i = 2; i < argc; ++i) {
        std::string_view const arg{argv[i]};
        if(arg.starts_with("socket=")) {
            path = arg.substr(7);
        } else if(arg.starts_with("seconds=")) {
            seconds = std::atoi(arg.substr(8).data());
        } else if(arg.starts_with("until=")) {
            try {
                untilLines.emplace_back(std::string{arg.substr(6)}, std::regex::extended);
            } catch(std::regex_error const& e) {
                std::fprintf(stderr, "%s: %s\n", argv[i], e.what());
                return 2;
            }
        } else {
            // the syntax now, before anything is sent (volts= / amps= with a stand-in Status)
            if(auto const p = Tui::parseDumpCommand(arg, Protocol::Status{}); !p) {
                std::fprintf(stderr, "%s\n", p.error().c_str());
                return 2;
            }
            commands.emplace_back(arg);
        }
    }
    bool const waitForLines = !untilLines.empty();
    std::mutex print;
    bool       matching = commands.empty();   // print: the commands are out, lines count for until=
    std::size_t       matched = 0;   // print: how many of untilLines have matched, in order
    std::atomic<bool> allMatched{false};
    auto const        say = [&](std::string const& line) {
        std::lock_guard const lock{print};
        std::printf("%s\n", line.c_str());
        std::fflush(stdout);
        if(matching && matched != untilLines.size() && std::regex_search(line, untilLines[matched]))
        {
            allMatched = ++matched == untilLines.size();
        }
    };
    std::atomic<unsigned> reports{0};
    Link                  link{path,
                               [&](Protocol::Report const& report) {
                  ++reports;
                  say(Tui::dumpLine(report));
                               },
                               [] {}};

    // with until= lines, no time limit: they are what the caller waits for
    auto const until = [&](auto done, auto timeout) {
        for(auto const end = Tui::Clock::now() + timeout;
            (waitForLines || Tui::Clock::now() < end) && !done();)
        {
            std::this_thread::sleep_for(20ms);
        }
        return done();
    };
    auto       lastState = Tui::LinkState::missing;
    auto       lastWhere = std::string{};
    auto const watch     = [&] {
        auto const s = link.snapshot();
        if(s.state != lastState || s.where != lastWhere) {
            lastState = s.state;
            lastWhere = s.where;
            say("link " + std::string{Tui::name(s.state)} + " " + s.where);
        }
        return s;
    };

    auto const open = [&] {
        auto const state = watch().state;
        return state != Tui::LinkState::missing && state != Tui::LinkState::refused;
    };
    if(!until(open, 2s)) {
        std::fprintf(stderr,
                     "cannot connect to %s - is `just log psu302` running, and no other tui?\n",
                     link.pattern().c_str());
        return 1;
    }
    if(!commands.empty()) {
        if(!until([&] { return watch().model.status.has_value(); }, Tui::silence)) {
            std::fprintf(stderr, "connected, but no Status from the board: nothing sent\n");
            return 1;
        }
        for(auto const& arg : commands) {
            auto const parsed = Tui::parseDumpCommand(arg, link.snapshot().model.status);
            if(!parsed) {
                std::fprintf(stderr, "%s\n", parsed.error().c_str());
                return 2;
            }
            say("sent " + Tui::describe(*parsed));
            if(&arg == &commands.back()) {   // its reply may come at once: until= counts from here
                std::lock_guard const lock{print};
                matching = true;
            }
            if(!link.send(*parsed)) { say("send failed: no link"); }
            // one at a time: the board drops a reply while the one before has not left (Link.hpp)
            std::this_thread::sleep_for(150ms);
        }
    }
    auto const end         = Tui::Clock::now() + std::chrono::seconds{seconds.value_or(2)};
    bool const timeLimited = !waitForLines || seconds.has_value();
    while(!(waitForLines && allMatched) && (!timeLimited || Tui::Clock::now() < end)) {
        watch();
        std::this_thread::sleep_for(50ms);
    }
    if(waitForLines && !allMatched) {
        std::fprintf(stderr, "the until= lines did not all come in %d s\n", *seconds);
        return 3;
    }
    if(reports == 0 && !waitForLines) {
        std::fprintf(stderr, "no report from the board in %d s\n", seconds.value_or(2));
        return 1;
    }
    return 0;
}

/// The entry line: what is being typed, for which command.
struct Entry {
    enum class Kind { none, volts, amps, fan, calibration };
    Kind        kind{Kind::none};
    std::string text;
    std::string error;

    [[nodiscard]] std::string_view prompt() const {
        switch(kind) {
        case Kind::volts:       return " voltage setpoint (V): ";
        case Kind::amps:        return " current limit (A): ";
        case Kind::fan:         return " fan (auto, or 0 .. 1000 per mille): ";
        case Kind::calibration: return " calibration vOut iOut vRead iRead vIn (ppm): ";
        case Kind::none:        break;
        }
        return "";
    }

    [[nodiscard]] Tui::Parsed parse(std::optional<Protocol::Status> const& last) const {
        switch(kind) {
        case Kind::volts:       return Tui::parseVolts(text, last);
        case Kind::amps:        return Tui::parseAmps(text, last);
        case Kind::fan:         return Tui::parseFan(text);
        case Kind::calibration: return Tui::parseCalibration(text);
        case Kind::none:        break;
        }
        return std::unexpected{"nothing to send"};
    }

    [[nodiscard]] bool accepts(char c) const {
        if(kind == Kind::fan) { return std::isalnum(static_cast<unsigned char>(c)) != 0; }
        if(kind == Kind::calibration) { return (c >= '0' && c <= '9') || c == ' ' || c == ','; }
        return (c >= '0' && c <= '9') || c == '.';
    }
};

std::string watts(std::int64_t microwatts) { return Tui::formatMicro(microwatts, 2) + " W"; }

std::string ago(Tui::TimePoint then,
                Tui::TimePoint now) {
    auto const ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - then).count();
    return Tui::formatMicro(ms * 1000, 1) + " s ago";
}

std::string lamp(bool        lit,
                 char const* label) {
    return std::string{lit ? "● " : "○ "} + label;
}

/// The screen: the Link's Model as the text the template shows (refresh() fills it, on the UI thread: from a key, a
/// button, or a task the Link's change posts), and the keys and buttons that send commands. Every value is the board's
/// last report; a command shows only as "last sent" and its answer.
class RemoteApp : public rtxui::Component<RemoteApp> {
public:
    // the head
    std::string linkLine  = "starting";
    std::string linkClass = "bad";

    // the boxes: their rows with a Status, the reason without one
    std::string waitingText  = "no Status from the board";
    std::string waitingClass = "muted";
    std::string statusClass  = "hidden";
    std::string outputText   = " ✘ off ";
    std::string outputClass  = "switch";
    std::string cvText       = lamp(false, "CV");
    std::string cvClass      = "lamp";
    std::string ccText       = lamp(false, "CC");
    std::string ccClass      = "lamp";
    std::string measuredText;
    std::string setText;
    std::string powerText;
    std::string inputText;
    std::string passText;
    std::string passClass = "hidden";
    std::string faultsText;
    std::string faultsClass;
    std::string ageText;
    std::string ageClass = "muted";
    std::string heatsinkText;
    std::string heatsinkClass;
    std::string fanText;
    int         fanDuty         = 0;   // the gauge: the fan's duty, of 1000
    std::string calMissingClass = "muted";
    std::string calClass        = "hidden";
    std::string vOutText;
    std::string iOutText;
    std::string vReadText;
    std::string iReadText;
    std::string vInText;
    std::string storedText;
    std::string storedClass;
    std::string answerRowClass = "hidden";
    std::string answerText;
    std::string answerClass;
    std::string sentText = "-";

    // the buttons and the line under them: the keys, a store waiting for its second S, or an entry
    std::string storeLabel = "[S] [S] store calibration";
    std::string hintClass;
    std::string armedClass = "hidden";
    std::string entryClass = "hidden";
    std::string promptText;
    std::string entryText;
    std::string entryError;

    std::string_view view = R"html(
      <div class="app">
        <div class="head">
          <span class="brand">psu302</span><span class="muted"> remote · </span><div class="link {linkClass}">● {linkLine}</div>
        </div>

        <div class="body">
          <div class="left">
            <div class="box">
              <div class="frame">
                <span class="{waitingClass}">{waitingText}</span>
                <div class="{statusClass}">
                  <div class="kv"><span class="k">output</span><div class="pair"><span class="{outputClass}">{outputText}</span><div class="note">(output and sense relay together)</div></div></div>
                  <div class="kv"><span class="k">regulates</span><div class="pair"><span class="{cvClass}">{cvText}</span><span class="{ccClass}">{ccText}</span></div></div>
                  <div class="kv"><span class="k">measured</span><div class="v strong">{measuredText}</div></div>
                  <div class="kv"><span class="k">set</span><div class="v">{setText}</div></div>
                  <div class="kv"><span class="k">power</span><div class="v">{powerText}</div></div>
                </div>
              </div>
              <div class="legend">OUTPUT</div>
            </div>
            <div class="box">
              <div class="frame">
                <span class="{waitingClass}">{waitingText}</span>
                <div class="{statusClass}">
                  <div class="kv"><span class="k">input</span><div class="v">{inputText}</div></div>
                  <div class="kv {passClass}"><span class="k">pass stage</span><div class="v">{passText}</div></div>
                  <div class="kv"><span class="k">faults</span><div class="v {faultsClass}">{faultsText}</div></div>
                  <div class="kv"><span class="k">status</span><div class="v {ageClass}">{ageText}</div></div>
                </div>
              </div>
              <div class="legend">INPUT AND FAULTS</div>
            </div>
          </div>

          <div class="right">
            <div class="box">
              <div class="frame">
                <span class="{waitingClass}">{waitingText}</span>
                <div class="{statusClass}">
                  <div class="kv"><span class="k">heatsink</span><div class="v {heatsinkClass}">{heatsinkText}</div></div>
                  <div class="kv"><span class="k">fan</span><div class="v">{fanText}</div></div>
                  <div class="kv"><span class="k"></span><progress value="{fanDuty}" max="1000" width="24" /></div>
                </div>
              </div>
              <div class="legend">HEAT</div>
            </div>
            <div class="box">
              <div class="frame">
                <div class="wrap {calMissingClass}">not reported yet - a Status does not carry it; it comes back after k (set) or S S (store)</div>
                <div class="{calClass}">
                  <div class="kv"><span class="k">vOut</span><div class="v">{vOutText}</div></div>
                  <div class="kv"><span class="k">iOut</span><div class="v">{iOutText}</div></div>
                  <div class="kv"><span class="k">vRead</span><div class="v">{vReadText}</div></div>
                  <div class="kv"><span class="k">iRead</span><div class="v">{iReadText}</div></div>
                  <div class="kv"><span class="k">vIn</span><div class="v">{vInText}</div></div>
                  <div class="{storedClass}">{storedText}</div>
                </div>
              </div>
              <div class="legend">CALIBRATION (ppm)</div>
            </div>
            <div class="box">
              <div class="frame">
                <div class="kv {answerRowClass}"><span class="k">last answer</span><div class="v wrap {answerClass}">{answerText}</div></div>
                <div class="kv"><span class="k">last sent</span><div class="v wrap">{sentText}</div></div>
              </div>
              <div class="legend">COMMANDS</div>
            </div>
          </div>
        </div>

        <div class="tools">
          <button class="go" onclick="pressOn">[o] output ON</button>
          <button class="danger" onclick="pressOff">[x] output OFF</button>
          <button onclick="pressVoltage">[v] voltage</button>
          <button onclick="pressCurrent">[i] current</button>
          <button onclick="pressFan">[f] fan</button>
          <button onclick="pressCalibration">[k] calibration</button>
          <button class="danger" onclick="pressStore">{storeLabel}</button>
        </div>
        <div class="footer {hintClass}">
          <span class="key">space</span><span> output off at once   </span><span class="key">g</span><span> ask for a Status   </span><span class="key">q</span><span> quits</span>
        </div>
        <div class="footer {armedClass}"><span class="warn">press S again to write the calibration to flash, any other key cancels</span></div>
        <div class="footer {entryClass}"><span>{promptText}</span><span class="entry">{entryText}_</span><span class="muted">  Enter sends, Esc cancels  </span><span class="error">{entryError}</span></div>
      </div>

      <style>
        self {
          --bg: rgb(18, 20, 25);
          --surface: rgb(24, 27, 34);
          --field: rgb(40, 44, 54);
          --border: rgb(62, 70, 88);
          --bright: white;
          --text: rgb(205, 210, 218);
          --muted: rgb(160, 166, 178);
          --dim: rgb(110, 116, 128);
          --ink: rgb(16, 18, 23);
          --accent: rgb(110, 190, 230);
          --hover: rgb(235, 190, 90);
          --key: rgb(235, 190, 90);
          --focus: rgb(59, 130, 246);
          --action: rgb(42, 78, 124);
          --go: rgb(30, 96, 60);
          --danger: rgb(120, 36, 36);
          --ok: rgb(110, 205, 130);
          --warn: rgb(235, 190, 90);
          --bad: rgb(245, 95, 85);
          --gauge: rgb(100, 140, 245);
          display: block;
          width: 100%;
          height: 100%;
          background-color: var(--bg);
          color: var(--text);
        }
        .app { display: flex; flex-direction: column; height: 100%; overflow: hidden; }
        .head { display: flex; height: 1; flex-shrink: 0; padding: 0 1; white-space: pre; overflow: hidden;
                background-color: var(--surface); }
        .head span { flex-shrink: 0; }
        .brand { color: var(--accent); font-weight: bold; }
        .link { flex-grow: 1; min-width: 0; overflow: hidden; }

        .body { display: flex; flex-grow: 1; gap: 1; padding: 0 1; overflow: hidden; }
        .left { display: flex; flex-direction: column; flex-grow: 1; flex-shrink: 1; min-width: 0; }
        .right { display: flex; flex-direction: column; width: 40; flex-shrink: 0; }
        .box { position: relative; flex-shrink: 0; }
        .frame { display: flex; flex-direction: column; border: round; border-color: var(--border); padding: 0 1; }
        .legend { position: absolute; top: 0; left: 2; z-index: 1; padding: 0 1; white-space: pre; font-weight: bold;
                  background-color: var(--bg); color: var(--accent); }

        .kv { display: flex; white-space: pre; overflow: hidden; }
        .k { width: 12; flex-shrink: 0; color: var(--muted); }
        .v { flex-grow: 1; min-width: 0; overflow: hidden; }
        /* the switch and the lamps keep their cells and the gap; what follows them is cut */
        .pair { display: flex; gap: 2; flex-grow: 1; min-width: 0; overflow: hidden; }
        .pair span { flex-shrink: 0; }
        .note { flex-shrink: 1; min-width: 0; overflow: hidden; color: var(--muted); }
        .wrap { white-space: pre-wrap; }
        .muted { color: var(--muted); }
        .strong { color: var(--bright); font-weight: bold; }
        .good { color: var(--ok); }
        .warn { color: var(--warn); font-weight: bold; }
        .bad { color: var(--bad); font-weight: bold; }
        .switch { color: var(--dim); font-weight: bold; }
        .switch.on { background-color: var(--ok); color: var(--ink); }
        .lamp { color: var(--dim); }
        .lamp.lit { color: var(--bright); font-weight: bold; }
        .lamp.cc { color: var(--warn); font-weight: bold; }
        progress::part(filled) { color: var(--gauge); }
        progress::part(empty) { background-color: var(--field); opacity: 1; }

        /* wraps: one line of buttons wider than the screen would widen the whole column and push the right one off */
        .tools { display: flex; flex-wrap: wrap; flex-shrink: 0; column-gap: 1; padding: 0 1; white-space: pre;
                 overflow: hidden; }
        button { flex-shrink: 0; white-space: pre; background-color: var(--action); color: var(--bright); opacity: 1; }
        button.go { background-color: var(--go); }
        button.danger { background-color: var(--danger); }
        button:hover { background-color: var(--hover); color: var(--ink); opacity: 1; }
        button:focus-visible { background-color: var(--focus); color: var(--bright); font-weight: bold; opacity: 1; }

        .footer { display: flex; height: 1; flex-shrink: 0; padding: 0 1; white-space: pre; overflow: hidden;
                  color: var(--dim); background-color: var(--surface); }
        .key { color: var(--key); font-weight: bold; }
        .entry { color: var(--bright); background-color: var(--field); font-weight: bold; }
        .error { color: var(--bad); font-weight: bold; }
        .hidden { display: none; }
      </style>
    )html";

    RemoteApp() {
        Bind(linkLine);
        Bind(linkClass);
        Bind(waitingText);
        Bind(waitingClass);
        Bind(statusClass);
        Bind(outputText);
        Bind(outputClass);
        Bind(cvText);
        Bind(cvClass);
        Bind(ccText);
        Bind(ccClass);
        Bind(measuredText);
        Bind(setText);
        Bind(powerText);
        Bind(inputText);
        Bind(passText);
        Bind(passClass);
        Bind(faultsText);
        Bind(faultsClass);
        Bind(ageText);
        Bind(ageClass);
        Bind(heatsinkText);
        Bind(heatsinkClass);
        Bind(fanText);
        Bind(fanDuty);
        Bind(calMissingClass);
        Bind(calClass);
        Bind(vOutText);
        Bind(iOutText);
        Bind(vReadText);
        Bind(iReadText);
        Bind(vInText);
        Bind(storedText);
        Bind(storedClass);
        Bind(answerRowClass);
        Bind(answerText);
        Bind(answerClass);
        Bind(sentText);
        Bind(storeLabel);
        Bind(hintClass);
        Bind(armedClass);
        Bind(entryClass);
        Bind(promptText);
        Bind(entryText);
        Bind(entryError);
        Bind(pressOn);
        Bind(pressOff);
        Bind(pressVoltage);
        Bind(pressCurrent);
        Bind(pressFan);
        Bind(pressCalibration);
        Bind(pressStore);
    }

    /// The link it shows and sends on (nullptr: none, before it goes).
    void attach(Link* link) {
        link_ = link;
        refresh();
    }

    /// For q; none in --render.
    void quitsWith(rtxui::Screen* screen) { screen_ = screen; }

    bool OnEvent(rtxui::Event event) override {
        auto const key = event.get_if<rtxui::Event::Keyboard>();
        // Ctrl+C (RTXUI ends the loop with it) and the other chords are not ours, not even in an entry
        if(!key || key->motion() == rtxui::Event::Keyboard::Released || key->modifier().ctrl()
           || key->modifier().alt())
        {
            return Component<RemoteApp>::OnEvent(event);
        }
        bool const handled = onKey(*key);
        refresh();
        return handled || Component<RemoteApp>::OnEvent(event);
    }

    // the buttons; a key does the same

    void pressOn() { act(Protocol::SetEnabled{true}); }

    void pressOff() { act(Protocol::SetEnabled{false}); }

    void pressVoltage() { open(Entry::Kind::volts); }

    void pressCurrent() { open(Entry::Kind::amps); }

    void pressFan() { open(Entry::Kind::fan); }

    void pressCalibration() { open(Entry::Kind::calibration); }

    // a flash erase stalls the board for up to 2 s: not on one key or click
    void pressStore() {
        entry_ = Entry{};
        if(armed_) {
            armed_ = false;
            send(Protocol::StoreCalibration{});
        } else {
            armed_ = true;
        }
        refresh();
    }

    void refresh() {
        if(link_ == nullptr) { return; }
        auto const  snap = link_->snapshot();
        auto const& m    = snap.model;
        auto const  now  = Tui::Clock::now();

        auto shown = snap;
        if(shown.where.empty()) { shown.where = link_->pattern(); }   // before the link's first try
        linkLine  = linkText(shown);
        linkClass = snap.state == Tui::LinkState::live    ? "good"
                  : snap.state == Tui::LinkState::waiting ? "warn"
                                                          : "bad";

        waitingText  = snap.state == Tui::LinkState::live ? "" : "no Status from the board";
        waitingClass = m.status ? "hidden" : "muted";
        statusClass  = m.status ? "" : "hidden";
        if(m.status) { showStatus(*m.status, snap.state != Tui::LinkState::live, m.statusAt, now); }

        calMissingClass = m.calibration ? "hidden" : "muted";
        calClass        = m.calibration ? "" : "hidden";
        if(m.calibration) {
            auto const& c = m.calibration->cal;
            vOutText      = std::to_string(c.vOutPpm);
            iOutText      = std::to_string(c.iOutPpm);
            vReadText     = std::to_string(c.vReadPpm);
            iReadText     = std::to_string(c.iReadPpm);
            vInText       = std::to_string(c.vInPpm);
            storedText    = m.calibration->stored ? "= flash" : "NOT in flash: S S stores it";
            storedClass   = m.calibration->stored ? "muted" : "warn";
        }

        answerRowClass = m.answer.empty() ? "hidden" : "";
        answerText     = m.answer.empty() ? "" : m.answer + "  (" + ago(m.answerAt, now) + ")";
        answerClass    = m.answerOk ? "" : "bad";
        sentText       = lastSent_;

        bool const entering = entry_.kind != Entry::Kind::none;
        storeLabel          = armed_ ? "[S] again: into the flash" : "[S] [S] store calibration";
        hintClass           = entering || armed_ ? "hidden" : "";
        armedClass          = !entering && armed_ ? "" : "hidden";
        entryClass          = entering ? "" : "hidden";
        promptText          = std::string{entry_.prompt()};
        entryText           = entry_.text;
        entryError          = entry_.error;
    }

private:
    void showStatus(Protocol::Status const& s,
                    bool                    stale,
                    Tui::TimePoint          at,
                    Tui::TimePoint          now) {
        outputText  = s.outputOn ? " ✔ ON " : " ✘ off ";
        outputClass = s.outputOn ? "switch on" : "switch";
        cvText      = lamp(s.constantVoltage, "CV");
        cvClass     = s.constantVoltage ? "lamp lit" : "lamp";
        ccText      = lamp(s.constantCurrent, "CC");
        ccClass     = s.constantCurrent ? "lamp cc" : "lamp";

        measuredText          = Tui::formatMicro(s.measuredMicrovolts, 4) + " V   "
                              + Tui::formatMicro(s.measuredMicroamps, 4) + " A";
        setText               = Tui::formatMicro(s.setMicrovolts, 4) + " V   "
                              + Tui::formatMicro(s.setMicroamps, 4) + " A";
        std::int64_t const uV = s.measuredMicrovolts;
        std::int64_t const uA = s.measuredMicroamps;
        powerText             = watts(uV * uA / 1'000'000) + " in the load";
        inputText             = Tui::formatMicro(std::int64_t{s.inputMillivolts} * 1000, 3) + " V";
        // the linear stage burns (Vin - Vout) x Iout
        passClass   = s.outputOn ? "" : "hidden";
        passText    = watts((std::int64_t{s.inputMillivolts} * 1000 - uV) * uA / 1'000'000)
                    + " in the darlingtons";
        faultsText  = Tui::faultText(s.faults);
        faultsClass = s.faults != 0 ? "bad" : "";
        ageText     = ago(at, now) + (stale ? " - STALE" : "");
        ageClass    = stale ? "bad" : "muted";

        bool const noReading = s.heatsinkCelsius == Protocol::Status::unknown;
        heatsinkText
          = noReading ? std::string{"no reading"} : std::to_string(s.heatsinkCelsius) + " C";
        heatsinkClass = noReading || s.heatsinkCelsius >= 70 ? "bad" : "";
        fanText = std::to_string(s.fanPermille / 10) + "." + std::to_string(s.fanPermille % 10)
                + " %   " + std::to_string(s.fanRpm) + " rpm";
        fanDuty = s.fanPermille;
    }

    /// One key: the entry first, then the commands. False: not ours - the arrows
    /// and Tab move the focus between the buttons, Enter presses the focused one (RTXUI).
    bool onKey(rtxui::Event::Keyboard const& key) {
        using K       = rtxui::Event::Keyboard;
        auto const cp = key.codepoint();
        // the entry takes every key while it is open - but the space bar still switches off
        if(entry_.kind != Entry::Kind::none) {
            if(key.special() == K::Escape) {
                entry_ = Entry{};
            } else if(key.special() == K::Return) {
                auto const parsed = entry_.parse(status());
                if(parsed) {
                    send(*parsed);
                    entry_ = Entry{};
                } else {
                    entry_.error = parsed.error();
                }
            } else if(key.special() == K::Backspace) {
                if(!entry_.text.empty()) { entry_.text.pop_back(); }
            } else if(cp == ' ' && entry_.kind != Entry::Kind::calibration) {
                entry_ = Entry{};
                send(Protocol::SetEnabled{false});
            } else if(cp > 0 && cp < 0x80 && entry_.accepts(static_cast<char>(cp))
                      && entry_.text.size() < 60)
            {
                entry_.text += static_cast<char>(cp);
                entry_.error.clear();
            }
            return true;
        }
        if(cp == 'q') {
            if(screen_ != nullptr) { screen_->Exit(); }
            return true;
        }
        // nothing to cancel: kept from RTXUI, which ends the loop on an Escape nobody took
        if(key.special() == K::Escape) { return true; }
        bool const wasArmed = armed_;
        if(cp != 0) { armed_ = false; }
        switch(cp) {
        case ' ':
        case 'x': send(Protocol::SetEnabled{false}); return true;
        case 'o': send(Protocol::SetEnabled{true}); return true;
        case 'g': send(Protocol::Get{}); return true;
        case 'S':
            if(wasArmed) {
                send(Protocol::StoreCalibration{});
            } else {
                armed_ = true;
            }
            return true;
        case 'v': open(Entry::Kind::volts); return true;
        case 'i': open(Entry::Kind::amps); return true;
        case 'f': open(Entry::Kind::fan); return true;
        case 'k': open(Entry::Kind::calibration); return true;
        default:  return false;
        }
    }

    [[nodiscard]] std::optional<Protocol::Status> status() const {
        return link_ == nullptr ? std::nullopt : link_->snapshot().model.status;
    }

    void open(Entry::Kind kind) {
        armed_ = false;
        entry_ = Entry{kind, {}, {}};
        // the calibration is five long numbers: start from the one in use, when it is known
        if(kind == Entry::Kind::calibration && link_ != nullptr) {
            if(auto const s = link_->snapshot(); s.model.calibration) {
                entry_.text = Tui::calibrationText(s.model.calibration->cal);
            }
        }
        refresh();
    }

    /// A button that sends: it closes an entry and disarms a store.
    void act(Protocol::Command const& command) {
        entry_ = Entry{};
        armed_ = false;
        send(command);
        refresh();
    }

    void send(Protocol::Command const& command) {
        bool const ok = link_ != nullptr && link_->send(command);
        lastSent_     = Tui::describe(command) + (ok ? "" : " - NOT sent, no link");
    }

    Link*          link_{};
    rtxui::Screen* screen_{};
    std::string    lastSent_{"-"};
    Entry          entry_;
    bool           armed_{false};   // S pressed (key or button) once: the next S stores
};

/// `keys=` as typed on a command line: \r (Enter), \e (Escape), \t, \n, \\ and \xHH stand for those bytes.
std::string unescape(std::string_view text) {
    std::string bytes;
    for(std::size_t i = 0; i < text.size(); ++i) {
        if(text[i] != '\\' || i + 1 == text.size()) {
            bytes += text[i];
            continue;
        }
        switch(char const c = text[++i]) {
        case 'r': bytes += '\r'; break;
        case 'n': bytes += '\n'; break;
        case 't': bytes += '\t'; break;
        case 'e': bytes += '\x1b'; break;
        case 'x':
            if(i + 2 < text.size() && std::isxdigit(static_cast<unsigned char>(text[i + 1])) != 0
               && std::isxdigit(static_cast<unsigned char>(text[i + 2])) != 0)
            {
                bytes
                  += static_cast<char>(std::stoi(std::string{text.substr(i + 1, 2)}, nullptr, 16));
                i += 2;
            } else {
                bytes += "\\x";
            }
            break;
        default: bytes += c; break;
        }
    }
    return bytes;
}

/// Where `text` starts on a screen RenderToString-style (rows of cells): its column and row, 0-based - the column
/// counted in code points, one cell each (the screen's buttons are ASCII).
std::optional<std::pair<int,
                        int>>
cellOf(std::string const& screen,
       std::string_view   text) {
    int         row   = 0;
    std::size_t start = 0;
    while(start <= screen.size()) {
        auto const end  = std::min(screen.find('\n', start), screen.size());
        auto const line = std::string_view{screen}.substr(start, end - start);
        if(auto const at = line.find(text); at != std::string_view::npos) {
            int column = 0;
            for(std::size_t b = 0; b < at; ++b) {
                if((static_cast<unsigned char>(line[b]) & 0xC0U) != 0x80U) { ++column; }
            }
            return std::pair{column, row};
        }
        start = end + 1;
        ++row;
    }
    return std::nullopt;
}

/// `--render [socket=PATH] [WxH] [until=REGEX | keys=TEXT | click=TEXT ...]`: the screen, headless, after the steps in
/// the order given - for the end-to-end test and for a look without a terminal. `until=` waits for a line as `--dump`
/// prints it (a report, or `link <state> <where>`) after the last keys/click (the first: from the start); `keys=`
/// types into the screen (unescape: `keys='v12\r'`); `click=` clicks where that text starts on the screen. No time
/// limit: the caller says what it waits for. Exit 1 if it never connected (in 2 s without until=; the screen is printed
/// all the same), 2 for a bad argument, 3 when a click= text is not on the screen.
int render(int    argc,
           char** argv) {
    struct Step {
        enum class Kind { until, keys, click };
        Kind                      kind;
        std::string               text;
        std::optional<std::regex> pattern;
    };

    std::string       path;
    int               width  = 130;
    int               height = 40;
    std::vector<Step> steps;
    for(int i = 2; i < argc; ++i) {
        std::string_view const arg{argv[i]};
        if(arg.starts_with("socket=")) {
            path = arg.substr(7);
        } else if(arg.starts_with("until=")) {
            try {
                steps.push_back({
                  Step::Kind::until,
                  std::string{arg.substr(6)},
                  std::regex{std::string{arg.substr(6)}, std::regex::extended}
                });
            } catch(std::regex_error const& e) {
                std::fprintf(stderr, "%s: %s\n", argv[i], e.what());
                return 2;
            }
        } else if(arg.starts_with("keys=")) {
            steps.push_back({Step::Kind::keys, unescape(arg.substr(5)), std::nullopt});
        } else if(arg.starts_with("click=") && arg.size() > 6) {
            steps.push_back({Step::Kind::click, std::string{arg.substr(6)}, std::nullopt});
        } else if(auto const x = arg.find('x');
                  x != std::string_view::npos && x != 0 && x + 1 != arg.size()
                  && arg.find_first_not_of("0123456789x") == std::string_view::npos)
        {
            width  = std::atoi(std::string{arg.substr(0, x)}.c_str());
            height = std::atoi(std::string{arg.substr(x + 1)}.c_str());
        } else {
            std::fprintf(stderr,
                         "unknown: %s (socket=PATH, WxH, until=REGEX, keys=TEXT, click=TEXT)\n",
                         argv[i]);
            return 2;
        }
    }
    bool const waitForLines
      = std::ranges::any_of(steps, [](Step const& s) { return s.kind == Step::Kind::until; });

    std::mutex mutex;
    std::vector<std::string>
               lines;   // every report and every change of the link, as --dump prints them
    auto const add = [&](std::string line) {
        std::lock_guard const lock{mutex};
        lines.push_back(std::move(line));
    };
    Link link{path, [&](Protocol::Report const& report) { add(Tui::dumpLine(report)); }, [] {}};
    auto lastState   = Tui::LinkState::missing;
    auto lastWhere   = std::string{};
    auto const watch = [&] {
        auto const s = link.snapshot();
        if(s.state != lastState || s.where != lastWhere) {
            lastState = s.state;
            lastWhere = s.where;
            add("link " + std::string{Tui::name(s.state)} + " " + s.where);
        }
        return s.state != Tui::LinkState::missing && s.state != Tui::LinkState::refused;
    };
    bool open = false;
    for(auto const end = Tui::Clock::now() + 2s;
        !(open = watch()) && (waitForLines || Tui::Clock::now() < end);)
    {
        std::this_thread::sleep_for(20ms);
    }

    auto app = rtxui::Ref<RemoteApp>::New();
    app->attach(&link);
    rtxui::HeadlessScreen screen{app, width, height};
    std::size_t           from = 0;   // until= looks from here: after the last keys= or click=
    auto const            mark = [&] {
        std::lock_guard const lock{mutex};
        from = lines.size();
    };
    if(!open) { steps.clear(); }   // nothing to wait for or send to: the screen as it is
    for(auto const& step : steps) {
        switch(step.kind) {
        case Step::Kind::until:
            for(bool found = false; !found;) {
                watch();
                {
                    std::lock_guard const lock{mutex};
                    for(; from < lines.size() && !found; ++from) {
                        found = std::regex_search(lines[from], *step.pattern);
                    }
                }
                if(!found) { std::this_thread::sleep_for(20ms); }
            }
            break;
        case Step::Kind::keys:
            mark();
            app->refresh();
            screen.Input(step.text);
            break;
        case Step::Kind::click:
            {
                mark();
                app->refresh();
                screen.Input("");
                auto const at = cellOf(screen.Text(), step.text);
                if(!at) {
                    std::printf("%s\n", screen.Text().c_str());
                    std::fprintf(stderr, "click=%s: not on the screen\n", step.text.c_str());
                    app->attach(nullptr);
                    return 3;
                }
                screen.Click(at->first, at->second);
                break;
            }
        }
    }
    watch();
    app->refresh();
    screen.Input("");
    std::printf("%s\n", screen.Text().c_str());
    app->attach(nullptr);
    return open ? 0 : 1;
}

}   // namespace

int main(int    argc,
         char** argv) {
    if(argc > 1 && std::string_view{argv[1]} == "--dump") { return dump(argc, argv); }
    if(argc > 1 && std::string_view{argv[1]} == "--render") { return render(argc, argv); }
    if(argc > 2 || (argc == 2 && std::string_view{argv[1]}.starts_with("-"))) {
        std::fprintf(stderr,
                     "usage: psu302_tui [duplex.0.sock | serial device]\n"
                     "       psu302_tui --dump [on|off|get|store|set=V,A|volts=V|amps=A|fan=auto|N|"
                     "cal=a,b,c,d,e ...] [seconds=N] [until=REGEX ...] [socket=PATH]\n"
                     "       psu302_tui --render [socket=PATH] [WxH] [until=REGEX | keys=TEXT | "
                     "click=TEXT ...]\n");
        return 2;
    }

    auto          app = rtxui::Ref<RemoteApp>::New();
    rtxui::Screen screen{app};
    screen.SetInline(
      false);   // the whole terminal (the alternate screen), not lines under the shell
    app->quitsWith(&screen);
    // after the screen: a task the link posts before the loop exists would be dropped
    Link link{argc > 1 ? argv[1] : "",
              [](Protocol::Report const&) {},
              [ui = app.get()] { rtxui::PostTask([ui] { ui->refresh(); }); }};
    app->attach(&link);
    screen.Loop();
    app->attach(nullptr);
    return 0;
}
