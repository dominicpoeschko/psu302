/* 12_flash: the chip's script (chip_stm32f413/linker/chip.ld) with sectors 9-11 kept out of the image: 9-10
   (0x080A 0000 - 0x080D FFFF, 2 x 128 KiB, RM0430 Rev 8 Table 5) hold the example's counter, 11 psu302's
   calibration (linker/app.ld). A J-Link download erases only the sectors its image covers. */
MEMORY{
    flash  (xr ) : ORIGIN = 0x08000000, LENGTH = 640K
    ram    (xrw) : ORIGIN = 0x20000000, LENGTH = 320K
}

INCLUDE common_flash.ld
INCLUDE common_ram.ld

INCLUDE common.ld
