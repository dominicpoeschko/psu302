# 03_fan

## What it shows

`Kvasir::Timer::Pwm`, `Kvasir::Exti::Line` and `Kvasir::Timer::Counter` on the fan header X6: 25 kHz
PWM on PB5 (TIM3 CH2, AF2), the tach on PB4 (EXTI4, rising edges, the board's 10k pull-up) timed
with TIM2 at 1 MHz. The duty steps 0, 300, 600, 1000 per mille every 5 s.

## Expected log

```
03_fan: PWM period 4000 counts (PSC 0), clock init ok
duty 0 permille: 0 edges/s, 0 rpm
...
duty 600 permille: 70 edges/s, 2100 rpm       (numbers depend on the fan)
duty 1000 permille: 100 edges/s, 3000 rpm
```

An Intel 4-pin fan gives two tach pulses per revolution. A fan that keeps turning at 0 per mille
has a minimum speed of its own (most do).
