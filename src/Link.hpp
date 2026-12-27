#pragma once
// One end of the host protocol (app/Protocol.hpp) over a byte transport: frames in, commands out;
// reports in, frames out. Two transports, both with read(span) -> what arrived and
// write(span) -> what did not fit:
//   - uc_log's duplex channel "control" (HW::ComBackend::DuplexChannel<0>), over the probe
//   - UartTransport<Port> below, USART1 on the DEBUG header
#include "app/Protocol.hpp"

#include <array>
#include <cstddef>
#include <kvasir/Util/StaticVector.hpp>
#include <optional>
#include <span>

template<typename Port>
struct UartTransport {
    static std::span<std::byte> read(std::span<std::byte> into) {
        std::size_t              n = 0;
        std::optional<std::byte> b;
        while(n < into.size() && Port::receive(b) && b.has_value()) { into[n++] = *b; }
        return into.first(n);
    }

    static std::span<std::byte const> write(std::span<std::byte const> bytes) {
        return bytes.subspan(Port::send(bytes));
    }
};

template<typename Transport>
class Link {
public:
    /// The next complete command, if one has arrived. Garbage between frames is skipped.
    std::optional<Protocol::Command> receive() {
        std::array<std::byte, 32> chunk{};
        for(auto const byte : Transport::read(chunk)) {
            if(in_.size() == in_.max_size()) { in_.clear(); }
            in_.push_back(byte);
        }
        while(!in_.empty()) {
            Protocol::Command command{};
            auto const        result = Protocol::Packager::unpack(in_, command);
            auto const        used   = result ? result->consumed : result.error().consumed;
            in_.erase(in_.begin(), std::next(in_.begin(), static_cast<std::ptrdiff_t>(used)));
            if(result) { return command; }
            if(used == 0) { break; }
        }
        return std::nullopt;
    }

    /// Queue a report; dropped if the last one has not left yet (the status comes again).
    void send(Protocol::Report const& report) {
        if(!flush()) { return; }
        out_.clear();
        sent_ = 0;
        if(!Protocol::Packager::pack(out_, report)) { out_.clear(); }
        static_cast<void>(flush());
    }

    /// True when nothing is waiting to go out any more; call once a main-loop turn.
    bool flush() {
        auto const pending = std::span<std::byte const>{out_}.subspan(sent_);
        auto const rest    = Transport::write(pending);
        sent_ += pending.size() - rest.size();
        // nobody reading (no probe attached, nothing on the UART buffer): give up on this one
        if(!rest.empty() && rest.size() == pending.size() && ++stalled_ > 10'000U) {
            out_.clear();
            sent_    = 0;
            stalled_ = 0;
        }
        if(rest.size() != pending.size()) { stalled_ = 0; }
        return sent_ == out_.size();
    }

private:
    Kvasir::StaticVector<std::byte, 96>  in_;
    Kvasir::StaticVector<std::byte, 128> out_;
    std::size_t                          sent_{};
    std::uint32_t                        stalled_{};
};
