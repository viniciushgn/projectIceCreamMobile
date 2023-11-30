my nds emulator
===============

a small nintendo ds emulator in C-style C++ with SDL2. ~2800 lines.
goal was to get animal crossing wild world running, and it does: intro, title screen,
"touch to start", the taxi ride and the name keyboard all work.

files:
  nds.h       shared types, the Cpu struct, function list
  cpu.cpp     ARM + Thumb interpreter (one copy of the code, runs both the ARM9 and the ARM7)
              plus the bios calls (done in C, no real bios needed)
  memory.cpp  memory maps of both cpus, vram banks, io registers, dma, timers, ipc fifo,
              cartridge reading, save chip, firmware/touchscreen (spi), real time clock
  video.cpp   2D engines A and B (text/affine/bitmap backgrounds, sprites, windows, blending)
  gpu3d.cpp   3D engine (matrices, lighting, clipping, triangle rasterizer, textures, z-buffer)
  main.cpp    loads the rom, "direct boot", main loop, input
  notes/      the stuff I wrote down while making it (start with notes/links.txt)
  make_test_rom.py  makes test.nds, a tiny arm9 test program (from the first version)

build (windows, msys2):
  pacman -S mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-SDL2
  ./build.sh
build (linux):
  g++ -O2 main.cpp cpu.cpp memory.cpp video.cpp gpu3d.cpp -o ndsemu -lSDL2

run:
  ndsemu.exe game.nds          (needs the unzipped .nds, saves go to game.sav next to it)

controls:
  arrows = dpad, X = A, Z = B, S = X, A = Y, Q = L, W = R, enter = start, right shift = select
  mouse on the bottom half of the window = touchscreen
  esc = quit

not done (yet?):
  sound, wifi, microphone
  3D: fog, edge marking, antialiasing, shadow polygons, translucent polygon sorting
  2D: mosaic, display capture, "main memory display" mode
  real cartridge boot (we skip the encrypted part and jump straight into the game)
  timing is very rough (instructions per scanline, not real cycles)

debug stuff (environment variables, I used these a lot):
  NDSDEBUG=1        print both cpus' state every 30 frames, dump memory to .bin files at --dump
  --dump N          run N frames, save shot.bmp and quit
  NDSSHOTS=100,200  save shot100.bmp, shot200.bmp ...
  NDSPRESS=500:3,600:100   hold key bit 3 (start) at frame 500, touch the screen (100) at frame 600
  NDSFAKETIME=1     clock starts at a fixed date so runs are the same every time
  NDSPROF=1         print where the arm9 spends its time (at --dump)
  NDSFIFO=1 / NDSRTC=1 / NDSSPI=1   log ipc messages / clock chip bytes / touchscreen bytes
  NDSLAYERS=hex     turn 2D layers off (bits 0-4 engine A bg0-3+obj, bits 8-12 engine B)
  disassemble dumps with: arm-none-eabi-objdump -D -b binary -marm --adjust-vma=0x02000000 ram.bin
