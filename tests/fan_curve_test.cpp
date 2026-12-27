// FanCurve.hpp against the PC tool's getFanPwmVal, through every transition.
#include "Check.hpp"
#include "app/FanCurve.hpp"

int main() {
    App::FanCurve f;
    Test::testCase("off below 32, the switching reading still 0");
    Test::check(f.update(20) == 0, "20 off");
    Test::check(f.update(31) == 0, "31 off");
    Test::check(f.update(32) == 0 && f.state() == App::FanCurve::State::control,
                "32 switches, answers 0");
    Test::testCase("control: (T - 30) * 80 + 100");
    Test::check(f.update(32) == 260, "32");
    Test::check(f.update(35) == 500, "35");
    Test::check(f.update(39) == 820, "39");
    Test::testCase("full from 40, back to control at 38");
    Test::check(f.update(40) == 1000 && f.state() == App::FanCurve::State::full, "40 full");
    Test::check(f.update(39) == 1000, "39 stays full");
    Test::check(f.update(38) == 740 && f.state() == App::FanCurve::State::control, "38 control");
    Test::testCase("off again at 30");
    Test::check(f.update(31) == 180, "31 control");
    Test::check(f.update(30) == 0 && f.state() == App::FanCurve::State::off, "30 off");
    Test::check(f.update(31) == 0, "31 stays off");
    return Test::finish();
}
