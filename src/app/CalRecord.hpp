#pragma once
// The calibration as it sits in flash: magic, the factors, a CRC-32 over all of it. A record that
// does not check out (erased flash, a torn write, what another image wrote) is not used - the
// defaults are. The magic tells a written record from erased (or zeroed) flash; nothing tells one
// image's layout from another's.
#include "Scaling.hpp"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace App {

/// CRC-32 (IEEE 802.3, reflected, init and xorout 0xFFFFFFFF): "123456789" -> 0xCBF43926.
constexpr std::uint32_t crc32(std::span<std::byte const> data) {
    std::uint32_t crc = 0xFFFF'FFFF;
    for(auto const b : data) {
        crc ^= static_cast<std::uint32_t>(b);
        for(int bit = 0; bit < 8; ++bit) {
            crc = (crc & 1U) != 0 ? (crc >> 1U) ^ 0xEDB8'8320U : crc >> 1U;
        }
    }
    return ~crc;
}

struct CalRecord {
    static constexpr std::uint32_t magicValue
      = 0x3330'3243;   // "C203" little endian: the 302's cal

    std::uint32_t        magic = magicValue;
    Scaling::Calibration cal{};
    std::uint32_t        crc = 0;

    static constexpr std::size_t words = 7;

    [[nodiscard]] constexpr std::array<std::uint32_t,
                                       words>
    toWords() const {
        std::array<std::uint32_t, words> w{magic,
                                           static_cast<std::uint32_t>(cal.vOutPpm),
                                           static_cast<std::uint32_t>(cal.iOutPpm),
                                           static_cast<std::uint32_t>(cal.vReadPpm),
                                           static_cast<std::uint32_t>(cal.iReadPpm),
                                           static_cast<std::uint32_t>(cal.vInPpm),
                                           0};
        w[words - 1] = crcOf(w);
        return w;
    }

    static constexpr std::uint32_t crcOf(std::array<std::uint32_t,
                                                    words> const& w) {
        std::array<std::byte, (words - 1) * 4> bytes{};
        for(std::size_t i = 0; i + 1 < words; ++i) {
            for(std::size_t b = 0; b < 4; ++b) {
                bytes[i * 4 + b] = static_cast<std::byte>((w[i] >> (8 * b)) & 0xFFU);
            }
        }
        return crc32(bytes);
    }

    /// The calibration stored in these words, if they are a valid record.
    static constexpr std::optional<Scaling::Calibration> decode(std::array<std::uint32_t,
                                                                           words> const& w) {
        if(w[0] != magicValue || w[words - 1] != crcOf(w)) { return std::nullopt; }
        Scaling::Calibration const c{.vOutPpm  = static_cast<std::int32_t>(w[1]),
                                     .iOutPpm  = static_cast<std::int32_t>(w[2]),
                                     .vReadPpm = static_cast<std::int32_t>(w[3]),
                                     .iReadPpm = static_cast<std::int32_t>(w[4]),
                                     .vInPpm   = static_cast<std::int32_t>(w[5])};
        if(!Scaling::plausible(c)) { return std::nullopt; }
        return c;
    }
};

}   // namespace App
