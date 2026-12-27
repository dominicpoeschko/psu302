/* psu302: the chip's script (chip_stm32f413/linker/chip.ld) with the last flash sector kept out of
   the image. Sector 11, 0x080E 0000 - 0x080F FFFF (128 KiB, RM0430 Rev 8 Table 5), holds the
   calibration record (src/CalStore.hpp): its own erase unit, so storing it never touches code. */
MEMORY{
    flash  (xr ) : ORIGIN = 0x08000000, LENGTH = 896K
    eeprom ( r ) : ORIGIN = 0x080E0000, LENGTH = 128K
    ram    (xrw) : ORIGIN = 0x20000000, LENGTH = 320K
}

INCLUDE common_flash.ld
INCLUDE common_eeprom.ld
INCLUDE common_ram.ld

INCLUDE common.ld
