#!/bin/bash
# run from msys2 ucrt64 shell (or call with C:\msys64\usr\bin\bash.exe -l build.sh)
export PATH=/ucrt64/bin:/usr/bin:$PATH
cd "$(dirname "$0")"
g++ -O2 -Wall main.cpp cpu.cpp memory.cpp video.cpp gpu3d.cpp -o ndsemu.exe -lmingw32 -lSDL2main -lSDL2
