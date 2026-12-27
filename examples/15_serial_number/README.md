# 15_serial_number

## What it shows

`Kvasir::serialNumber()` and `Kvasir::serialNumberString()` on the STM32F413 (chip_stm32f413
`src/chip/SerialNumber.hpp`), the two names every chip package has (RP: 8 bytes from the flash's unique ID, SAM: the 128-bit serial number, here 12
bytes): the 96-bit unique device ID (RM0430 Rev 8 35.1, base 0x1FFF 7A10, U_ID[31:0] at offset 0, [63:32] at 4,
[95:64] at 8), each word copied in memory byte order, and its text from the SDK's one helper
(`Kvasir::hexString`, `kvasir/Util/HexString.hpp`: two upper-case digits a byte, in the bytes' order). The example
reads the three words again with the volatile `Memory::load` and judges: the bytes equal the words, the text is the
bytes' hex, and the ID is neither all zeros nor all ones. The chip contract row `serialNumber` (tests/conformance)
holds on every chip.

## Expected log

Written from the code, **not run on the board yet** (run owed, `plans/refactor_analysis/sam_board_runs.md`, step 140):

```
boot: <version> reset cause: ...
SERIAL|UID|0x........|0x........|0x........
SERIAL|CHECK|serialNumber(): the three UID words from U_ID[31:0] up, in memory byte order|ok
SERIAL|TEXT|<24 hex digits: the three words' bytes, lowest address first>
SERIAL|CHECK|serialNumberString(): the 12 bytes as 24 upper-case hex digits|ok
SERIAL|CHECK|the UID is neither all zeros nor all ones|ok
SERIAL|DONE|ok=3|fail=0
```

The UID words through the printer (`read 0x1FFF7A10 12`) must be the `SERIAL|UID` line's.
