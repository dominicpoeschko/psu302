// Scaling.hpp against the board's PC tool's formulas (in double), and round trips.
#include "app/Scaling.hpp"

#include "Check.hpp"

#include <cmath>
#include <cstdlib>

using namespace App::Scaling;

int main() {
    Calibration const cal{};
    Calibration const unity{1'000'000, 1'000'000, 1'000'000, 1'000'000, 1'000'000};

    Test::testCase("setpoint codes match the PC tool: lround(V / (4.096*9/2^18) * v_out_cali)");
    bool vOk = true;
    bool iOk = true;
    for(std::int64_t uV = 0; uV <= 36'000'000; uV += 12'345) {
        double const       v    = static_cast<double>(uV) / 1e6;
        long const         tool = std::lround((v / ((4.096 * 9.0) / 262144.0)) * 0.99933);
        std::int64_t const ours = voltageCode(uV, cal);
        if(std::llabs(ours - tool) > 1) { vOk = false; }
    }
    for(std::int64_t uA = 0; uA <= 9'000'000; uA += 3'001) {
        double const       a    = static_cast<double>(uA) / 1e6;
        long const         tool = std::lround(((((a / 20) * 9) / 4.096) * 262144.0) * 0.99893);
        std::int64_t const ours = currentCode(uA, cal);
        if(std::llabs(ours - tool) > 1) { iOk = false; }
    }
    Test::check(vOk, "voltage codes within one LSB of the tool");
    Test::check(iOk, "current codes within one LSB of the tool");

    Test::testCase("clamping");
    Test::check(voltageCode(-1'000'000, cal) == 0, "negative voltage -> 0");
    Test::check(voltageCode(100'000'000, cal) == 262'143, "far above full scale -> top");
    Test::check(currentCode(100'000'000, cal) == 262'143, "far above full scale -> top");

    Test::testCase("code -> value -> code round trip");
    bool trip = true;
    for(std::uint32_t code = 0; code < 262'144; code += 97) {
        if(voltageCode(voltageOfCode(code, cal), cal) != code) { trip = false; }
        if(currentCode(currentOfCode(code, cal), cal) != code) { trip = false; }
    }
    Test::check(trip, "round trip");

    Test::testCase("measurements match the PC tool: raw28 / 2^28 * 4.096 * 9 / v_read_cali");
    bool mOk = true;
    for(std::int64_t raw = -(1 << 20); raw < (1 << 28); raw += 99'991) {
        double const toolV = static_cast<double>(raw) / 268435456.0 * 4.096 * 9.0 / 0.99929;
        double const toolI = static_cast<double>(raw) / 268435456.0 * 4.096 / 9.0 / 0.99895 * 20;
        if(std::fabs(static_cast<double>(measuredMicrovolts(raw, cal)) - toolV * 1e6) > 1.0) {
            mOk = false;
        }
        if(std::fabs(static_cast<double>(measuredMicroamps(raw, cal)) - toolI * 1e6) > 1.0) {
            mOk = false;
        }
    }
    Test::check(mOk, "within 1 uV / 1 uA");
    Test::check(measuredMicrovolts(1 << 27, unity) == 18'432'000, "half scale = 18.432 V");
    Test::check(measuredMicroamps(1 << 27, unity) == 4'551'111, "half scale = 4.551 A");

    Test::testCase("the input voltage matches the PC tool with its own factor");
    bool inOk = true;
    for(std::uint32_t counts = 0; counts < 4096; counts += 7) {
        double const tool
          = static_cast<double>(counts) * (3.3 / 4096.0) * (100000.0 / 4700.0) * 1.053;
        if(std::fabs(static_cast<double>(inputMillivolts(counts, cal)) - tool * 1e3) > 2.0) {
            inOk = false;
        }
    }
    Test::check(inOk, "within 2 mV of the tool's reading");

    Test::testCase("plausible");
    Test::check(plausible(cal), "defaults");
    Test::check(!plausible(Calibration{.vOutPpm = 0}), "zero factor");
    return Test::finish();
}
