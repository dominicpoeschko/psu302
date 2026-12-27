// RelaySequencer.hpp: one coil at a time, Pulse (20 ms) each, the order of the two relays, unknown state at boot.
#include "Check.hpp"
#include "app/RelaySequencer.hpp"

#include <chrono>
#include <vector>

struct FakeClock {
    using duration   = std::chrono::microseconds;
    using rep        = duration::rep;
    using period     = duration::period;
    using time_point = std::chrono::time_point<FakeClock, duration>;
};

using T = FakeClock::time_point;
using App::Coil;

namespace {
// Runs the sequencer in 100 us steps until idle; returns the coils in the order they were driven
// and checks each was held exactly Pulse and never two at once.
std::vector<Coil> run(App::RelaySequencer<T>& r,
                      T&                      now,
                      bool&                   pulsesOk) {
    std::vector<Coil> order;
    Coil              last = Coil::none;
    T                 since{};
    for(int i = 0; i < 2000 && (r.busy() || last != Coil::none); ++i) {
        Coil const c = r.update(now);
        if(c != last) {
            if(last != Coil::none && now - since != App::RelaySequencer<T>::pulse) {
                pulsesOk = false;
            }
            if(c != Coil::none) { order.push_back(c); }
            since = now;
            last  = c;
        }
        now += std::chrono::microseconds{100};
    }
    return order;
}
}   // namespace

int main() {
    App::RelaySequencer<T> r;
    T                      now{std::chrono::seconds{1}};
    bool                   pulsesOk = true;

    Test::testCase("boot: unknown state, off wanted -> sense reset, then power reset");
    r.unknownState();
    r.request(false);
    auto order = run(r, now, pulsesOk);
    Test::check(order == std::vector<Coil>{Coil::signalReset, Coil::powerReset}, "order");
    Test::check(r.isOff() && !r.busy(), "off");

    Test::testCase("on: power set, then sense set");
    r.request(true);
    order = run(r, now, pulsesOk);
    Test::check(order == std::vector<Coil>{Coil::powerSet, Coil::signalSet}, "order");
    Test::check(r.isOn(), "on");

    Test::testCase("on again: nothing to do");
    r.request(true);
    order = run(r, now, pulsesOk);
    Test::check(order.empty(), "no pulse");

    Test::testCase("off while switching on: finishes the running pulse, then goes back off");
    r.request(false);
    run(r, now, pulsesOk);
    now += std::chrono::milliseconds{10};   // past the recovery after the last pulse
    r.request(true);
    static_cast<void>(r.update(now));   // power set starts
    r.request(false);
    order = run(r, now, pulsesOk);
    Test::check(order == std::vector<Coil>{Coil::powerSet, Coil::powerReset},
                "order (sense is already reset)");
    Test::check(r.isOff(), "off");

    Test::testCase("the setpoint is 0 while the relays move, live once both sit on");
    {
        App::RelaySequencer<T> q;
        T                      t{std::chrono::seconds{1}};
        q.unknownState();
        q.request(false);
        bool okOff = true;
        run(q, t, okOff);
        q.request(true);
        bool everLiveEarly = false;
        for(int i = 0; i < 2000 && q.busy(); ++i) {
            static_cast<void>(q.update(t));
            if(q.setpointLive() && !q.isOn()) { everLiveEarly = true; }
            t += std::chrono::microseconds{100};
        }
        static_cast<void>(q.update(t));
        Test::check(!everLiveEarly, "never live while switching on");
        Test::check(q.isOn() && q.setpointLive(), "live once on");

        Test::testCase("off: the setpoint drops at once, the sense relay waits SetpointSettle");
        t += std::chrono::milliseconds{50};
        static_cast<void>(q.update(t));   // live at this moment
        T const lastLive = t;
        q.request(false);
        Test::check(!q.setpointLive(), "0 at once");
        T firstCoil{};
        for(int i = 0; i < 2000; ++i) {
            t += std::chrono::microseconds{100};
            if(q.update(t) != Coil::none) {
                firstCoil = t;
                break;
            }
        }
        Test::check(firstCoil - lastLive >= App::RelaySequencer<T>::setpointSettle,
                    "no coil before 5 ms");
        Test::check(firstCoil - lastLive
                      < App::RelaySequencer<T>::setpointSettle + std::chrono::milliseconds{1},
                    "and not much later");
        bool       okOff2   = true;
        auto const offOrder = run(q, t, okOff2);
        Test::check(offOrder == std::vector<Coil>{Coil::signalReset, Coil::powerReset},
                    "sense first (still running when run() starts), then the output relay");
        Test::check(q.isOff() && !q.setpointLive(), "off, setpoint 0");

        Test::testCase("off requested while switching on: never live");
        q.request(true);
        static_cast<void>(q.update(t));
        q.request(false);
        bool live = false;
        for(int i = 0; i < 2000 && q.busy(); ++i) {
            static_cast<void>(q.update(t));
            live = live || q.setpointLive();
            t += std::chrono::microseconds{100};
        }
        Test::check(!live, "never live");
    }

    Test::testCase(
      "urgentOff: the output relay first (after SetpointSettle), then sense; on is ignored until "
      "done");
    {
        App::RelaySequencer<T> q;
        T                      t{std::chrono::seconds{10}};
        q.request(true);
        while(q.busy()) {
            static_cast<void>(q.update(t));
            t += std::chrono::microseconds{100};
        }
        for(int i = 0; i < 100; ++i) {   // 10 ms on and live: past Recovery, the setpoint carried
            static_cast<void>(q.update(t));
            t += std::chrono::microseconds{100};
        }
        Test::check(q.setpointLive(), "live");
        q.urgentOff();
        Test::check(q.update(t) == Coil::none, "the setpoint drops first: no coil yet");
        t += App::RelaySequencer<T>::setpointSettle;
        Test::check(q.update(t) == Coil::powerReset,
                    "powerReset after SetpointSettle, before sense");
        q.request(true);
        Test::check(!q.wanted(), "a request during urgentOff is ignored");
        std::vector<Coil> urgentOrder{Coil::powerReset};
        Coil              last = Coil::powerReset;
        for(int i = 0; i < 2000 && (q.busy() || last != Coil::none); ++i) {
            t += std::chrono::microseconds{100};
            Coil const coil = q.update(t);
            if(coil != last && coil != Coil::none) { urgentOrder.push_back(coil); }
            last = coil;
        }
        Test::check(urgentOrder == std::vector<Coil>{Coil::powerReset, Coil::signalReset}, "order");
        Test::check(q.isOff() && !q.urgent(), "off, urgent done");
        q.request(true);
        Test::check(q.wanted(), "requests count again");
    }

    Test::check(pulsesOk, "every pulse 20 ms");
    return Test::finish();
}
