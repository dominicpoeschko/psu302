// Protocol.hpp: every command and report through aglio's Packager and back; a corrupted and a
// split frame.
#include "app/Protocol.hpp"

#include "Check.hpp"

#include <vector>

namespace {
template<typename Variant>
bool roundTrip(Variant const& in) {
    std::vector<std::byte> buffer;
    if(!Protocol::Packager::pack(buffer, in)) { return false; }
    Variant    out{};
    auto const r = Protocol::Packager::unpack(buffer, out);
    return r && r->consumed == buffer.size() && out.index() == in.index();
}
}   // namespace

int main() {
    Test::testCase("every command");
    Test::check(roundTrip(Protocol::Command{
                  Protocol::SetOutput{12'000'000, 1'500'000}
    }),
                "SetOutput");
    Test::check(roundTrip(Protocol::Command{Protocol::SetEnabled{true}}), "SetEnabled");
    Test::check(roundTrip(Protocol::Command{Protocol::SetFan{Protocol::SetFan::automatic}}),
                "SetFan");
    Test::check(roundTrip(Protocol::Command{Protocol::SetCalibration{}}), "SetCalibration");
    Test::check(roundTrip(Protocol::Command{Protocol::StoreCalibration{}}), "StoreCalibration");
    Test::check(roundTrip(Protocol::Command{Protocol::Get{}}), "Get");

    Test::testCase("every report, within MaxSize");
    Protocol::Status s{};
    s.measuredMicrovolts = -5;
    s.heatsinkCelsius    = Protocol::Status::unknown;
    Test::check(roundTrip(Protocol::Report{s}), "Status");
    Test::check(roundTrip(Protocol::Report{Protocol::CalibrationReport{}}), "CalibrationReport");
    Test::check(roundTrip(Protocol::Report{Protocol::Ack{Protocol::Ack::Code::refused}}), "Ack");

    Test::testCase("values survive");
    {
        std::vector<std::byte>  buffer;
        Protocol::Command const in{
          Protocol::SetOutput{-3, 2'147'483'647}
        };
        Protocol::Packager::pack(buffer, in);
        Protocol::Command out{};
        auto const        r = Protocol::Packager::unpack(buffer, out);
        auto const*       o = std::get_if<Protocol::SetOutput>(&out);
        Test::check(r && o != nullptr && o->microvolts == -3 && o->microamps == 2'147'483'647,
                    "SetOutput values");
    }

    Test::testCase("a flipped byte is refused, a split frame waits");
    {
        std::vector<std::byte> buffer;
        Protocol::Packager::pack(buffer, Protocol::Command{Protocol::SetEnabled{true}});
        auto broken = buffer;
        broken.back() ^= std::byte{0x01};
        Protocol::Command out{};
        Test::check(!Protocol::Packager::unpack(broken, out), "corrupt refused");
        auto       half = std::span<std::byte const>{buffer}.first(buffer.size() / 2);
        auto const r    = Protocol::Packager::unpack(half, out);
        Test::check(!r && r.error().consumed == 0, "partial frame consumes nothing");
    }
    return Test::finish();
}
