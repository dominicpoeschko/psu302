// CalRecord.hpp: the CRC-32 check value, encode/decode, every rejected record.
#include "Check.hpp"
#include "app/CalRecord.hpp"

#include <array>
#include <cstring>

int main() {
    Test::testCase("CRC-32 check value");
    std::array<std::byte, 9> nine{};
    std::memcpy(nine.data(), "123456789", 9);
    Test::check(App::crc32(nine) == 0xCBF4'3926U, "123456789");

    Test::testCase("round trip");
    App::CalRecord r{};
    r.cal.vOutPpm = 1'000'123;
    auto const w  = r.toWords();
    auto       d  = App::CalRecord::decode(w);
    Test::check(d.has_value() && *d == r.cal, "decoded");

    Test::testCase("rejected: erased, zeroed, wrong magic, a flipped bit, implausible");
    std::array<std::uint32_t, App::CalRecord::words> erased{};
    erased.fill(0xFFFF'FFFF);
    Test::check(!App::CalRecord::decode(erased), "erased");
    erased.fill(0);
    Test::check(!App::CalRecord::decode(erased), "zeroed");
    auto bad = w;
    bad[0] ^= 1;
    Test::check(!App::CalRecord::decode(bad), "magic");
    for(std::size_t i = 1; i < App::CalRecord::words; ++i) {
        bad = w;
        bad[i] ^= 0x100;
        Test::check(!App::CalRecord::decode(bad), "flipped bit");
    }
    App::CalRecord silly{};
    silly.cal.vInPpm = 2'000'000;
    Test::check(!App::CalRecord::decode(silly.toWords()), "implausible factor");
    return Test::finish();
}
