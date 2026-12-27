# 05_spi_adc

## What it shows

`Kvasir::Spi::Master` receive-only use on the two LTC2401 ADCs (V on SPI1 PA5/PA6, I on SPI5
PB0/PA12). CS low and SDO low means a conversion is ready (EOC); then four bytes are clocked in. F0
is held high: the ADC's internal oscillator, 50 Hz rejection. The raw 32-bit words are logged, at
the ADC's rate: one conversion every 160 ms with F0 high (50 Hz rejection, LTC2401 data sheet Table 3).

## Expected log

```
05_spi_adc: SCK 1562500 Hz (SPI1) / 1562500 Hz (SPI5)
V: word 0x20012345 -> 74565 counts of 2^28, normal, clamped false
I: word 0x20000a10 -> 2576 counts of 2^28, normal, clamped false
...
```

2^28 counts are the 4.096 V reference: with the output off both channels sit near 0. "SDO stayed low
after the frame - no LTC2401?" means MISO reads low with nothing driving it; "is not a frame" is a
word the part cannot send (kvasir_devices' decode table).
