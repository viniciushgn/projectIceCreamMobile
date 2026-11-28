# projectIceCreamMobile

Old attempt at making an NDS emulator, its not competitive with DraStic but it does boot animal crossing

CRAZY HUGE credit to GBATEK by Martin Korth - https://problemkaputt.de/gbatek.htm

every register, memory address and bit in this emulator comes from here.

  sections I used the most:
    "DS Memory Map", "DS Memory Control" (VRAMCNT, WRAMCNT, EXMEMCNT)
    "DS Interrupts", "DS Timers", "DS DMA Transfers", "DS Inter Process Communication (IPC)"
    "DS Video" (DISPCNT, BG control, OBJ attributes, windows, blending, master brightness)
    "DS 3D Video" (geometry commands, matrices, polygon attributes, texture formats)
    "DS Cartridges" (ROMCTRL, the B7 read command, AUXSPI for the save chip)
    "DS Serial Peripheral Interface Bus (SPI)" (firmware, touchscreen TSC2046, power chip)
    "DS Real-Time Clock (RTC)"
    "DS Firmware User Settings" (what the fake firmware needs to contain)
    "BIOS Functions" (the swi calls, LZ77 format, CRC16)
    "ARM CPU Reference" (instruction encodings, flags, modes, the ARM/Thumb opcode tables)

for the cpu used these
  ARM Architecture Reference Manual (ARMv5 edition) - exact behaviour of every instruction,
    especially the barrel shifter special cases and LDM/STM with the ^ bit
    
  ARM946E-S Technical Reference Manual - the cp15 registers (DTCM/ITCM position, halt)
  
  ARM7TDMI Technical Reference Manual

to see how other people did it

melonDS source code - https://github.com/melonDS-emu/melonDS  (very readable, good for timing details)

melonDS blog - https://melonds.kuribo64.net/  (post gold on weird hardware behaviour)

DeSmuME source code - older but has a lot of comments

for 2d graphics in general

Tonc (GBA programming tutorial), the DS 2D engines are 2 upgraded GBA ppus

tools

arm-none-eabi-objdump (from devkitPro or msys2) to disassemble memory dumps
devkitPro / libnds if you want to write your own test programs
armwrestler test rom - tests if your cpu instructions are right

helpful souls post here !!!

r/EmuDev and its discord

controls:

┌─────────────┬───────────┐
│     Key     │ DS button │
├─────────────┼───────────┤
│ arrows      │ D-pad     │
├─────────────┼───────────┤
│ X           │ A         │
├─────────────┼───────────┤
│ Z           │ B         │
├─────────────┼───────────┤
│ S           │ X         │
├─────────────┼───────────┤
│ A           │ Y         │
├─────────────┼───────────┤
│ Q / W       │ L / R     │
├─────────────┼───────────┤
│ Enter       │ Start     │
├─────────────┼───────────┤
│ Right Shift │ Select    │
├─────────────┼───────────┤
│ Esc         │ quit      │
└─────────────┴───────────┘
