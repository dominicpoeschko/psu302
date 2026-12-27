# 02_timer_tick

## What it shows

`Kvasir::Timer::Tick`: TIM13's update interrupt at 50 kHz - the rate the firmware's DAC dither runs
at - counted in the ISR and compared with the SysTick clock once a second.

## Expected log

```
02_timer_tick: TIM13 PSC 0 ARR 1999 from 100000000 Hz, clock init ok
50000 ticks in 1000000 us: 50000 Hz
50000 ticks in 1000000 us: 50000 Hz
```

A count off by one now and then is the boundary between two seconds; a steady difference means the
timer clock is not what `ClockTree::timerHz<Rcc::Bus::apb1>` says.
