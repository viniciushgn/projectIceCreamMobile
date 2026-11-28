# projectIceCreamMobile

Old attempt at making an NDS emulator. It's not competitive with DraStic, but it does boot *Animal Crossing*.

## Credits & References

### Hardware Documentation
CRAZY HUGE credit to **[GBATEK](https://problemkaputt.de/gbatek.htm)** by Martin Korth, every register, memory address, and bit in this emulator comes from here.

**Sections I used the most:**
* **DS Memory Map & DS Memory Control:** `VRAMCNT`, `WRAMCNT`, `EXMEMCNT`
* **DS Interrupts, Timers, DMA Transfers, & IPC**
* **DS Video:** `DISPCNT`, BG control, OBJ attributes, windows, blending, master brightness
* **DS 3D Video:** geometry commands, matrices, polygon attributes, texture formats
* **DS Cartridges:** `ROMCTRL`, the `B7` read command, `AUXSPI` for the save chip
* **DS Serial Peripheral Interface Bus (SPI):** firmware, touchscreen (`TSC2046`), power chip
* **DS Real-Time Clock (RTC)**
* **DS Firmware User Settings:** what the fake firmware needs to contain
* **BIOS Functions:** the SWI calls, LZ77 format, CRC16
* **ARM CPU Reference:** instruction encodings, flags, modes, and the ARM/Thumb opcode tables

### CPU Manuals
* **ARM Architecture Reference Manual (ARMv5 edition)** — exact behaviour of every instruction, especially the barrel shifter special cases and `LDM`/`STM` with the `^` bit
* **ARM946E-S Technical Reference Manual** — the CP15 registers (DTCM/ITCM position, halt)
* **ARM7TDMI Technical Reference Manual**

### Reference Emulators
* **[melonDS source code](https://github.com/melonDS-emu/melonDS)** — very readable, good for timing details
* **[melonDS blog](https://melonds.kuribo64.net/)** — pure gold on weird hardware behaviour
* **DeSmuME source code** — older, but has a lot of helpful comments

### 2D Graphics
* **Tonc** (GBA programming tutorial) — the DS 2D engines are essentially two upgraded GBA PPUs

### Tools & Test ROMs
* `arm-none-eabi-objdump` (from devkitPro or MSYS2) — to disassemble memory dumps
* **devkitPro / libnds** — if you want to write your own test programs
* **armwrestler** test ROM — tests if your CPU instructions are right

### Community
* **r/EmuDev** and its Discord — helpful souls post here!

---

## Controls

| Key | DS Button |
| :--- | :--- |
| **Arrow Keys** | D-pad |
| **X** | A |
| **Z** | B |
| **S** | X |
| **A** | Y |
| **Q / W** | L / R |
| **Enter** | Start |
| **Right Shift** | Select |
| **Esc** | Quit |
