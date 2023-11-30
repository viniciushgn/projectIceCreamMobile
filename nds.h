// shared stuff for all the files
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;

// one of these for each cpu
struct Cpu {
    int num;  // 9 or 7
    u32 r[16];
    u32 cpsr, spsr;
    u32 bankSP[6], bankLR[6], bankSPSR[6];
    bool jumped, halted;
    u32 ime, ie, iflag;  // interrupt regs live here
    bool waiting; u32 waitMask;  // for the IntrWait bios call
    // timers
    u16 tmReload[4], tmCount[4], tmCnt[4];
    u32 tmSub[4];
    // dma
    u32 dmaSrc[4], dmaDst[4], dmaCnt[4];
    u32 dmaCurSrc[4], dmaCurDst[4];
    // ipc
    u16 ipcSync;      // our output nibble (bits 8-11) + irq enable (bit 14)
    u16 fifoCnt;
    u32 fifo[16];     // our RECEIVE fifo
    int fifoLen;
    u32 fifoLast;
};

extern Cpu cpu9, cpu7;
extern Cpu* c;   // the cpu currently running

// memory.cpp
extern u8 ram[], wram[], wram7[], itcm[], dtcm[], pal[], oam[], vram[];
extern u8 io9[], io7[];
extern u32 dtcmBase;
extern u8 *bgA[32], *objA[16], *bgB[8], *objB[8], *texSlot[32], *texPal[6];
extern u8 *bgAext[4], *objAext, *bgBext[4], *objBext;
extern u8* rom; extern u32 romSize;
extern u16 keys, extKeys;
extern int touchX, touchY;
extern int vcount;
extern int frameNum;
u8 rd8(u32 a);
u16 rd16(u32 a);
u32 rd32(u32 a);
void wr8(u32 a, u8 v);
void wr16(u32 a, u16 v);
void wr32(u32 a, u32 v);
void irq(Cpu* cp, int bit);
void dmaTrigger(Cpu* cp, int mode);
void tickTimers(Cpu* cp, int cycles);
void makeFirmware();
void saveFlush();
void loadSave(const char* name);
u16 crc16(u16 crc, u8* p, int len);

// cpu.cpp
void cpuStep();
void cpuReset(Cpu* cp, u32 entry);
void setCPSR(u32 v);

// video.cpp
extern u32 screen[256 * 384];
void drawLine(int y);
void latchAffine();

// gpu3d.cpp
extern u16 color3d[256 * 192];  // bit15 = something drawn
extern u8 alpha3d[256 * 192];
void gxWrite(u32 a, u32 v);
u32 gxRead(u32 a);
void gxVblank();
void gxIrqCheck();
