# projectIceCream

A Nintendo DS emulator (educational!) written from scratch in C-style C++, the final result of a lifelong curiosity about this piece of hardware (I still remember seeing an image of it on a magazine and thinking you'd play two games at the same time with it). Runs on SDL2. It boots
*Animal Crossing: Wild World*, one of the games of all time. 

<p align="center">
  <img src="Captura%20de%20tela%202026-11-28%20122459.png" width="520" alt="Animal Crossing: Wild World running in projectIceCream">
</p>

The project ended in 2023. Two CPUs, shared memory
buses, two 2D engines and a fixed-function 3D pipeline. It is not meant to compete with proper emulators like melonDS or DraStic.
Ask me (email me) anything you're curious about!
## What is implemented

- **CPU.** One ARM and Thumb interpreter that runs both the ARM9 (ARMv5TE) and the ARM7 (ARMv4T),
  including CP15 (ITCM/DTCM placement, halt). BIOS calls (SWI) are implemented in C, so no BIOS dump
  is needed.
- **Memory and I/O.** Memory maps of both CPUs, VRAM bank mapping, I/O registers, DMA, timers,
  interrupts and the IPC FIFO.
- **Cartridge and peripherals.** ROM reads, save chip over AUXSPI (saves go to `game.sav`), SPI
  firmware, the TSC2046 touchscreen, the power chip and the real-time clock.
- **2D graphics.** Both engines: text, affine and bitmap backgrounds, sprites, windows, blending and
  master brightness.
- **3D graphics.** Geometry engine (matrix stacks, lighting, clipping) and a triangle rasterizer with
  textures and a z-buffer.
- **Boot.** Direct boot: the emulator does what the BIOS and firmware would do and jumps straight into
  the game, with a generated firmware image.

### Not implemented (yet?)

- Sound, Wi-Fi, microphone.
- 3D: fog, edge marking, anti-aliasing, shadow polygons, translucent polygon sorting.
- 2D: mosaic, display capture, main-memory display mode.
- Booting through the encrypted cartridge path.
- Accurate timing: the emulator runs a fixed number of instructions per scanline, not real cycles.

## Building

Windows (MSYS2, UCRT64 shell):

```sh
pacman -S mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-SDL2
./build.sh
```

Linux:

```sh
g++ -O2 main.cpp cpu.cpp memory.cpp video.cpp gpu3d.cpp -o ndsemu -lSDL2
```

## Running

```sh
ndsemu game.nds              # an unzipped .nds file
ndsemu game.nds --dump N     # also write RAM and I/O dumps at frame N, for debugging
```

No games, BIOS or firmware files are included, you criminal! Use dumps of games you own.

### Controls

| Key | DS |
| :-- | :-- |
| Arrow keys | D-pad |
| X / Z | A / B |
| S / A | X / Y |
| Q / W | L / R |
| Enter | Start |
| Right Shift | Select |
| Mouse on the bottom screen | Touchscreen |
| Esc | Quit |

## Code layout

| File | Contents |
| :-- | :-- |
| `nds.h` | Shared types, the CPU state, function declarations |
| `cpu.cpp` | ARM/Thumb interpreter and high-level BIOS calls |
| `memory.cpp` | Memory maps, VRAM banks, I/O, DMA, timers, IPC, cartridge, SPI devices, RTC |
| `video.cpp` | 2D engines A and B |
| `gpu3d.cpp` | 3D geometry engine and rasterizer |
| `main.cpp` | ROM loading, direct boot, main loop, input |
| `make_test_rom.py` | Builds `test.nds`, a small hand-assembled ARM9 test program |
| `notes/` | Notes written during development (start with `notes/links.txt`) |

## References

Almost every register, address and bit in this emulator comes from
[GBATEK](https://problemkaputt.de/gbatek.htm) by Martin Korth, not enough credit can be given. In particular the sections on the DS
memory map and memory control, interrupts, timers, DMA, IPC, 2D and 3D video, cartridges, SPI, the RTC,
firmware user settings, BIOS functions and the ARM CPU reference. Other sources:

- *ARM Architecture Reference Manual* (ARMv5), for exact instruction behaviour, especially barrel
  shifter edge cases and LDM/STM with the S bit.
- *ARM946E-S* and *ARM7TDMI Technical Reference Manuals*, for CP15 and core details.
- [melonDS](https://github.com/melonDS-emu/melonDS) source code and
  [blog](https://melonds.kuribo64.net/), for timing details and unusual hardware behaviour.
- DeSmuME source code.
- [Tonc](https://www.coranac.com/tonc/), the GBA programming tutorial; the DS 2D engines are upgraded
  GBA PPUs.
- Tools: `arm-none-eabi-objdump` (devkitPro or MSYS2) for disassembling memory dumps, devkitPro/libnds
  for test programs, and the armwrestler test ROM for checking CPU instructions.

Thanks to the r/EmuDev community and their Discord server!
