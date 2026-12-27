// SetpointRamp.hpp: up at 1 V/ms, down at once, never past the target.
#include "Check.hpp"
#include "app/SetpointRamp.hpp"

#include <chrono>
#include <cstdint>

struct FakeClock {
    using duration   = std::chrono::microseconds;
    using rep        = duration::rep;
    using period     = duration::period;
    using time_point = std::chrono::time_point<FakeClock, duration>;
};

using T  = FakeClock::time_point;
using us = std::chrono::microseconds;

int main() {
    // 1 V in codes: 8 / 1125 x 1e6 = 7111.1 (Scaling.hpp)
    constexpr std::uint32_t fiveVolts = 35'556;   // 5 V
    T                       t{std::chrono::seconds{1}};

    Test::testCase("from 0: 1 V/ms, in main-loop passes of 37 us");
    {
        App::SetpointRamp<T> r;
        Test::check(r.update(fiveVolts, t) == 0, "starts at 0");
        std::uint32_t c        = 0;
        bool          monotone = true;
        T const       start    = t;
        while(t - start < us{1000}) {
            t += us{37};
            auto const n = r.update(fiveVolts, t);
            monotone     = monotone && n >= c;
            c            = n;
        }
        // 1 ms (to the last pass at 1036 us): 7111 codes a ms, minus at most one code lost a pass
        Test::check(c > 7000 && c <= 7400, "about 1 V after 1 ms");
        Test::check(monotone, "never down while rising");
        while(t - start < us{6000}) {
            t += us{37};
            c = r.update(fiveVolts, t);
        }
        Test::check(c == fiveVolts, "5 V reached after ~5 ms, exactly");
        t += us{37};
        Test::check(r.update(fiveVolts, t) == fiveVolts, "and stays");
    }

    Test::testCase("down: at once");
    {
        App::SetpointRamp<T> r;
        static_cast<void>(r.update(0, t));
        for(int i = 0; i < 300; ++i) {
            t += us{37};
            static_cast<void>(r.update(fiveVolts, t));
        }
        t += us{1};
        Test::check(r.update(1000, t) == 1000, "to 1000 codes in one pass");
        t += us{1};
        Test::check(r.update(0, t) == 0, "to 0 in one pass");
    }

    Test::testCase("passes shorter than one code: the time adds up");
    {
        App::SetpointRamp<T> r;
        static_cast<void>(r.update(fiveVolts, t));
        T const       start = t;
        std::uint32_t c     = 0;
        while(t - start < us{1000}) {
            t += us{1};   // 7.1 codes a us: one code every pass, rounding kept by holding last_
            c = r.update(fiveVolts, t);
        }
        Test::check(c > 6000 && c <= 7200, "still about 1 V after 1 ms");
    }
    return Test::finish();
}
