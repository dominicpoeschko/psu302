// 07_adc_vin: Kvasir::Adc::Single - UNREGULATED_SENSE on ADC1_IN1 (PA1, 100k/4.7k divider). 16
// samples averaged every 100 ms, logged as counts and as millivolts at the pin (VREF+ = 3.3 V).
#include "HWConfig.hpp"
//
#include <array>
#include <chip/Adc.hpp>
#include <chrono>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

using Vin = Kvasir::Adc::Single<HW::ClockTree, 1, HW::Board::UnregulatedSense>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::ClockRecovery,
                                         HW::LedPinConfig,
                                         Vin>;

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    UC_LOG_I("07_adc_vin: ADC clock {} Hz (ADCPRE {})", Vin::adcHz, Vin::adcpre);
    Kvasir::Every<Clock> tick{std::chrono::milliseconds{100}};
    while(true) {
        if(tick.due()) {
            std::uint32_t sum = 0;
            unsigned      n   = 0;
            for(int i = 0; i < 16; ++i) {
                if(auto c = Vin::read()) {
                    sum += *c;
                    ++n;
                }
            }
            if(n != 0) {
                std::uint32_t const counts = sum / n;
                UC_LOG_I("{} counts, {} mV at the pin", counts, counts * 3300U / 4095U);
            } else {
                UC_LOG_E("no end of conversion");
            }
        }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
