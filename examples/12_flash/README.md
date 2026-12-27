# 12_flash

A record in the STM32F413's own flash that survives a power cut at any moment: `Kvasir::Flash::CellStore` on
`Kvasir::Nvm::Region`. A boot counter lives in sectors 9-10 (2 x 128 KiB from 0x080A 0000, RM0430 Rev 8 Table 5);
every boot stores the next count. The image judges itself.

## What it shows

- **`Kvasir::Nvm::Region<Base, Sectors>`** (`chip/Flash.hpp`): sectors of one size as a `Kvasir::Hal::NorRegion`
  (Kvasir_SDK `kvasir/Hal/Flash.hpp`, `Hal::FlashRegionBase` holds the bounds, the page split and the image check). `Base`
  must start a sector and the sectors must have one size - a compile error otherwise (`chip/FlashLayout.hpp`,
  host test `chip_stm32f413/tests`). A page is 16 bytes, the 128-bit flash row no write may cross (RM0430 3.5.4,
  PGAERR); erased words of a page are not programmed.
- **`Kvasir::Flash::CellStore<Region, std::uint32_t>`**: `load`, `stats`, `store` (sequence, block, cell, whether
  it erased a block first - a 128 KiB erase stalls every flash read for up to 2 s, DS11581 Rev 7 Table 51),
  and a reload after `forget()` that reads the flash again.
- **The image check**: a CellStore over sectors 0-1 (the image's own) is refused with
  `CellError::overlapsImage` and nothing is erased (the first word of the flash is compared before and after):
  `Hal::FlashRegionBase::outsideImage()` compares the region with `_LINKER_image_end_flash_`.
- **Its own linker script** (`flash.ld`, flash 640K): the image ends before sector 9, so a J-Link download erases
  neither the counter nor psu302's calibration in sector 11 (`linker/app.ld`).
- The boot report (`Kvasir::Boot::Report<>` in the Startup list).

## Expected log

`flash_sanitize`, the first boot after a chip erase (`no boot count 0`; later boots count up; `, erased the block
first` appears when the ring enters a block that is not blank):

```
FLASH|region outside the image|ok
12_flash: no boot count 0 (sequence 0, block 0, cell 0, 8192 cells scanned)
12_flash: stored 1 as sequence 1 in block 0 cell 0 (<us>)
FLASH|store|ok
FLASH|read back after forget|ok
FLASH|region over the image refused|ok
FLASH|DONE|ok=4|fail=0
```

Not run on the board yet (plans/refactor_analysis/sam_board_runs.md): the numbers in the second and third line are
what the code says, not a measurement.
