# 04_usart_echo

## What it shows

`Kvasir::Usart::Port`: USART1 on the DEBUG header X3 (PB6 TX, PB7 RX, AF7), 115200 8N1, 3.3 V TTL.
"psu302" is sent at boot, then every received byte is echoed. Test with a 3.3 V USB-serial adapter:
`picocom -b 115200 /dev/ttyUSB0`.

## Expected log

```
04_usart_echo: USART1 BRR 434 (115200 Hz from 50000000 Hz)
echoed 0 bytes, 0 overruns, 0 dropped
echoed 12 bytes, 0 overruns, 0 dropped
```
