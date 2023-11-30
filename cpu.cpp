// the cpu interpreter (ARM + Thumb), same code runs both the ARM9 and ARM7
// c points to whichever cpu is running right now
#include "nds.h"
#include <limits.h>

Cpu cpu9, cpu7;
Cpu* c;
int shc;  // carry from the shifter. global because lazy

// so I didnt have to rewrite everything when there were 2 cpus
#define r (c->r)
#define cpsr (c->cpsr)
#define spsr (c->spsr)
#define bankSP (c->bankSP)
#define bankLR (c->bankLR)
#define bankSPSR (c->bankSPSR)
#define jumped (c->jumped)
#define halted (c->halted)

#define FLAG_C ((cpsr >> 29) & 1)
#define THUMB ((cpsr >> 5) & 1)

int modeIndex(u32 m)
{
    switch (m & 0x1F) {
    case 0x11: return 1;  // fiq
    case 0x12: return 2;  // irq
    case 0x13: return 3;  // svc
    case 0x17: return 4;  // abt
    case 0x1B: return 5;  // und
    }
    return 0;  // usr / sys
}

void setCPSR(u32 v)
{
    int o = modeIndex(cpsr), n = modeIndex(v);
    if (o != n) {
        bankSP[o] = r[13]; bankLR[o] = r[14]; bankSPSR[o] = spsr;
        r[13] = bankSP[n]; r[14] = bankLR[n]; spsr = bankSPSR[n];
    }
    cpsr = v;
}

void setNZ(u32 v) { cpsr = (cpsr & 0x3FFFFFFF) | (v & 0x80000000) | (v == 0 ? 0x40000000 : 0); }
void setC(int cy) { if (cy) cpsr |= 0x20000000; else cpsr &= ~0x20000000; }
void setV(int v) { if (v) cpsr |= 0x10000000; else cpsr &= ~0x10000000; }

// a + b + cin. subtraction is a + ~b + 1 so this does everything
u32 addc(u32 a, u32 b, u32 cin, bool s)
{
    u64 res = (u64)a + b + cin;
    u32 r32 = (u32)res;
    if (s) {
        setNZ(r32);
        setC((int)(res >> 32));
        setV(((~(a ^ b)) & (a ^ r32)) >> 31);
    }
    return r32;
}

u32 ror(u32 v, int n)
{
    n &= 31;
    if (n == 0) return v;
    return (v >> n) | (v << (32 - n));
}

// write a register, pc writes mean a jump
void wreg(int n, u32 v)
{
    if (n == 15) { r[15] = THUMB ? (v & ~1) : (v & ~3); jumped = true; }
    else r[n] = v;
}

// same but bit 0 picks arm/thumb (bx, ldr pc, pop pc on armv5)
void wregBX(int n, u32 v)
{
    if (n != 15) { r[n] = v; return; }
    if (v & 1) { cpsr |= 0x20; r[15] = v & ~1; }
    else { cpsr &= ~0x20; r[15] = v & ~3; }
    jumped = true;
}

bool checkCond(u32 cond)
{
    u32 n = cpsr >> 31, z = (cpsr >> 30) & 1, cc = (cpsr >> 29) & 1, v = (cpsr >> 28) & 1;
    switch (cond) {
    case 0: return z;
    case 1: return !z;
    case 2: return cc;
    case 3: return !cc;
    case 4: return n;
    case 5: return !n;
    case 6: return v;
    case 7: return !v;
    case 8: return cc && !z;
    case 9: return !cc || z;
    case 10: return n == v;
    case 11: return n != v;
    case 12: return !z && n == v;
    case 13: return z || n != v;
    case 14: return true;
    }
    return false;
}

// type: 0 lsl 1 lsr 2 asr 3 ror
u32 doShift(int type, u32 v, u32 amt, bool isImm)
{
    shc = FLAG_C;
    if (amt == 0) {
        if (!isImm) return v;
        switch (type) {  // the weird special cases for #0
        case 0: return v;
        case 1: shc = v >> 31; return 0;                         // lsr #32
        case 2: shc = v >> 31; return shc ? 0xFFFFFFFF : 0;      // asr #32
        case 3: { u32 res = (FLAG_C << 31) | (v >> 1); shc = v & 1; return res; }  // rrx
        }
    }
    switch (type) {
    case 0:
        if (amt < 32) { shc = (v >> (32 - amt)) & 1; return v << amt; }
        shc = (amt == 32) ? (v & 1) : 0;
        return 0;
    case 1:
        if (amt < 32) { shc = (v >> (amt - 1)) & 1; return v >> amt; }
        shc = (amt == 32) ? (v >> 31) : 0;
        return 0;
    case 2:
        if (amt < 32) { shc = ((s32)v >> (amt - 1)) & 1; return (u32)((s32)v >> amt); }
        shc = v >> 31;
        return shc ? 0xFFFFFFFF : 0;
    case 3:
        amt &= 31;
        if (amt == 0) { shc = v >> 31; return v; }
        shc = (v >> (amt - 1)) & 1;
        return ror(v, amt);
    }
    return v;
}

// bios calls done in C instead of running a real bios
static void lz77(u32 src, u32 dst)
{
    u32 size = rd32(src) >> 8;
    src += 4;
    while (size) {
        u8 flags = rd8(src++);
        for (int i = 0; i < 8 && size; i++, flags <<= 1) {
            if (flags & 0x80) {
                u8 b1 = rd8(src++), b2 = rd8(src++);
                int len = (b1 >> 4) + 3, disp = (((b1 & 15) << 8) | b2) + 1;
                while (len-- && size) { wr8(dst, rd8(dst - disp)); dst++; size--; }
            } else {
                wr8(dst++, rd8(src++));
                size--;
            }
        }
    }
}

static void rlDecomp(u32 src, u32 dst)
{
    u32 size = rd32(src) >> 8;
    src += 4;
    while (size) {
        u8 f = rd8(src++);
        if (f & 0x80) {
            int len = (f & 0x7F) + 3;
            u8 b = rd8(src++);
            while (len-- && size) { wr8(dst++, b); size--; }
        } else {
            int len = (f & 0x7F) + 1;
            while (len-- && size) { wr8(dst++, rd8(src++)); size--; }
        }
    }
}

void swi(int num)
{
    switch (num) {
    case 0x03: break;  // WaitByLoop, just skip it
    case 0x04: case 0x05: {  // IntrWait, VBlankIntrWait
        if (num == 5) { r[0] = 1; r[1] = 1; }
        c->ime = 1;
        u32 flagAddr = c->num == 9 ? dtcmBase + 0x3FF8 : 0x0380FFF8;
        if (r[0] & 1) wr32(flagAddr, rd32(flagAddr) & ~r[1]);  // throw away old ones
        c->waitMask = r[1];
        c->waiting = true;  // cpuStep checks the flags
        break;
    }
    case 0x06: case 0x07: halted = true; break;  // Halt, Sleep
    case 0x09: {  // Div
        s32 a = r[0], b = r[1];
        if (b == 0) { printf("swi div by 0!\n"); break; }
        if (a == INT_MIN && b == -1) { r[0] = a; r[1] = 0; r[3] = a; break; }
        s32 q = a / b;
        r[0] = q; r[1] = a % b; r[3] = q < 0 ? -q : q;
        break;
    }
    case 0x0B: {  // CpuSet
        u32 src = r[0], dst = r[1], cnt = r[2] & 0x1FFFFF;
        bool fill = r[2] & (1 << 24), word = r[2] & (1 << 26);
        for (u32 i = 0; i < cnt; i++) {
            if (word) { wr32(dst, rd32(src)); dst += 4; if (!fill) src += 4; }
            else { wr16(dst, rd16(src)); dst += 2; if (!fill) src += 2; }
        }
        break;
    }
    case 0x0C: {  // CpuFastSet, always 32 bit, count rounded up to 8
        u32 src = r[0], dst = r[1], cnt = r[2] & 0x1FFFFF;
        bool fill = r[2] & (1 << 24);
        cnt = (cnt + 7) & ~7;
        for (u32 i = 0; i < cnt; i++) { wr32(dst, rd32(src)); dst += 4; if (!fill) src += 4; }
        break;
    }
    case 0x0D: {  // Sqrt (slow way but it works)
        u32 v = r[0], res = 0;
        while ((u64)(res + 1) * (res + 1) <= v) res++;
        r[0] = res;
        break;
    }
    case 0x0E: {  // GetCRC16
        u16 crc = r[0];
        for (u32 i = 0; i < r[2]; i++) { u8 b = rd8(r[1] + i); crc = crc16(crc, &b, 1); }
        r[0] = crc;
        break;
    }
    case 0x0F: r[0] = 0; break;  // IsDebugger, no
    case 0x11: case 0x12: lz77(r[0], r[1]); break;
    case 0x14: case 0x15: rlDecomp(r[0], r[1]); break;
    case 0x08: case 0x1A: case 0x1B: case 0x1C: r[0] = 0; break;  // sound stuff, we have no sound
    default:
        printf("unknown swi %02X on arm%d at %08X\n", num, c->num, r[15]);
    }
}

// cp15, only the bits we need
void coproc(u32 op)
{
    if (((op >> 8) & 15) != 15 || c->num != 9) return;
    int crn = (op >> 16) & 15, rd = (op >> 12) & 15, crm = op & 15, op2 = (op >> 5) & 7;
    if (op & (1 << 20)) {  // MRC
        u32 v = 0;
        if (crn == 0 && crm == 0 && op2 == 0) v = 0x41059461;  // cpu id
        else if (crn == 9 && crm == 1 && op2 == 0) v = dtcmBase | 0x0A;
        if (rd != 15) r[rd] = v;
    } else {  // MCR
        u32 v = r[rd];
        if (crn == 9 && crm == 1 && op2 == 0) dtcmBase = v & 0xFFFFC000;
        if (crn == 7 && ((crm == 0 && op2 == 4) || (crm == 8 && op2 == 2))) halted = true;  // wait for interrupt
        // caches / mpu / itcm: ignored
    }
}

void dataProc(u32 op)
{
    int opc = (op >> 21) & 15;
    bool S = (op >> 20) & 1;
    int rn = (op >> 16) & 15, rd = (op >> 12) & 15;
    u32 op2;
    if (op & (1 << 25)) {
        int rot = ((op >> 8) & 15) * 2;
        op2 = ror(op & 0xFF, rot);
        shc = rot ? (op2 >> 31) : FLAG_C;
    } else {
        int type = (op >> 5) & 3;
        u32 v = r[op & 15];
        if (op & 0x10) op2 = doShift(type, v, r[(op >> 8) & 15] & 0xFF, false); // pc should be +12 here, ignoring
        else op2 = doShift(type, v, (op >> 7) & 31, true);
    }
    u32 a = r[rn];
    u32 res = 0;
    bool logic = false, write = true;
    switch (opc) {
    case 0x0: res = a & op2; logic = true; break;                 // AND
    case 0x1: res = a ^ op2; logic = true; break;                 // EOR
    case 0x2: res = addc(a, ~op2, 1, S); break;                   // SUB
    case 0x3: res = addc(op2, ~a, 1, S); break;                   // RSB
    case 0x4: res = addc(a, op2, 0, S); break;                    // ADD
    case 0x5: res = addc(a, op2, FLAG_C, S); break;               // ADC
    case 0x6: res = addc(a, ~op2, FLAG_C, S); break;              // SBC
    case 0x7: res = addc(op2, ~a, FLAG_C, S); break;              // RSC
    case 0x8: res = a & op2; logic = true; write = false; break;  // TST
    case 0x9: res = a ^ op2; logic = true; write = false; break;  // TEQ
    case 0xA: addc(a, ~op2, 1, S); write = false; break;          // CMP
    case 0xB: addc(a, op2, 0, S); write = false; break;           // CMN
    case 0xC: res = a | op2; logic = true; break;                 // ORR
    case 0xD: res = op2; logic = true; break;                     // MOV
    case 0xE: res = a & ~op2; logic = true; break;                // BIC
    case 0xF: res = ~op2; logic = true; break;                    // MVN
    }
    if (S && logic) { setNZ(res); setC(shc); }
    if (write) {
        if (rd == 15) {
            if (S) setCPSR(spsr);  // exception return (movs pc, lr etc)
            wreg(15, res);
        } else r[rd] = res;
    }
}

void singleTransfer(u32 op)
{
    bool I = (op >> 25) & 1, P = (op >> 24) & 1, U = (op >> 23) & 1;
    bool B = (op >> 22) & 1, W = (op >> 21) & 1, L = (op >> 20) & 1;
    int rn = (op >> 16) & 15, rd = (op >> 12) & 15;
    u32 off;
    if (I) off = doShift((op >> 5) & 3, r[op & 15], (op >> 7) & 31, true);
    else off = op & 0xFFF;
    u32 base = r[rn];
    u32 newbase = U ? base + off : base - off;
    u32 addr = P ? newbase : base;
    if (L) {
        u32 val = B ? rd8(addr) : ror(rd32(addr), (addr & 3) * 8);
        if ((!P || W) && rn != rd) r[rn] = newbase;
        wregBX(rd, val);
    } else {
        u32 val = r[rd];
        if (rd == 15) val += 4;
        if (B) wr8(addr, val); else wr32(addr, val);
        if (!P || W) r[rn] = newbase;
    }
}

void blockTransfer(u32 op)
{
    bool P = (op >> 24) & 1, U = (op >> 23) & 1, S = (op >> 22) & 1, W = (op >> 21) & 1, L = (op >> 20) & 1;
    int rn = (op >> 16) & 15;
    u32 list = op & 0xFFFF;
    int n = 0;
    for (int i = 0; i < 16; i++) if (list & (1 << i)) n++;
    if (n == 0) return;  // weird edge case, skip
    u32 base = r[rn];
    u32 addr;
    if (U) addr = base + (P ? 4 : 0);
    else addr = base - n * 4 + (P ? 0 : 4);
    u32 newbase = U ? base + n * 4 : base - n * 4;
    // S bit without pc = use the user mode registers (the os does this for thread switching)
    bool userBank = S && !(L && (list & 0x8000));
    u32 oldPsr = cpsr;
    if (userBank) setCPSR((cpsr & ~0x1F) | 0x1F);
    for (int i = 0; i < 16; i++) {
        if (!(list & (1 << i))) continue;
        if (L) {
            u32 v = rd32(addr);
            if (i == 15) {
                if (S) { setCPSR(spsr); wreg(15, v); }
                else wregBX(15, v);
            } else r[i] = v;
        } else {
            u32 v = r[i];
            if (i == 15) v += 4;
            wr32(addr, v);
        }
        addr += 4;
    }
    if (userBank) setCPSR(oldPsr);
    if (W && !(L && (list & (1 << rn)))) r[rn] = newbase;
}

void armExec(u32 op, u32 cur)
{
    // BX / BLX register
    if ((op & 0x0FFFFFD0) == 0x012FFF10) {
        u32 t = r[op & 15];
        if (op & 0x20) r[14] = cur + 4;
        wregBX(15, t);
        return;
    }
    // CLZ
    if ((op & 0x0FFF0FF0) == 0x016F0F10) {
        u32 v = r[op & 15];
        int n = 0;
        while (n < 32 && !(v & (0x80000000u >> n))) n++;
        r[(op >> 12) & 15] = n;
        return;
    }
    // MUL / MLA
    if ((op & 0x0FC000F0) == 0x00000090) {
        int rd = (op >> 16) & 15, rn = (op >> 12) & 15, rs = (op >> 8) & 15, rm = op & 15;
        u32 res = r[rm] * r[rs];
        if (op & (1 << 21)) res += r[rn];
        r[rd] = res;
        if (op & (1 << 20)) setNZ(res);
        return;
    }
    // UMULL SMULL UMLAL SMLAL
    if ((op & 0x0F8000F0) == 0x00800090) {
        int hi = (op >> 16) & 15, lo = (op >> 12) & 15, rs = (op >> 8) & 15, rm = op & 15;
        u64 res;
        if (op & (1 << 22)) res = (u64)((s64)(s32)r[rm] * (s64)(s32)r[rs]);
        else res = (u64)r[rm] * r[rs];
        if (op & (1 << 21)) res += ((u64)r[hi] << 32) | r[lo];
        r[lo] = (u32)res;
        r[hi] = (u32)(res >> 32);
        if (op & (1 << 20)) cpsr = (cpsr & 0x3FFFFFFF) | (r[hi] & 0x80000000) | (res == 0 ? 0x40000000 : 0);
        return;
    }
    // armv5 dsp multiplies: SMLAxy SMLAWy SMULWy SMLALxy SMULxy
    if ((op & 0x0F900090) == 0x01000080) {
        int opc = (op >> 21) & 3, rd = (op >> 16) & 15, rn = (op >> 12) & 15, rs = (op >> 8) & 15, rm = op & 15;
        s32 a = (op & 0x20) ? (s32)r[rm] >> 16 : (s16)r[rm];
        s32 b = (op & 0x40) ? (s32)r[rs] >> 16 : (s16)r[rs];
        if (opc == 0) {
            s64 sum = (s64)(a * b) + (s32)r[rn];
            r[rd] = (u32)sum;
            if (sum != (s32)sum) cpsr |= 0x08000000;  // Q flag
        } else if (opc == 1) {
            s64 res = ((s64)(s32)r[rm] * b) >> 16;
            if (!(op & 0x20)) {
                s64 sum = res + (s32)r[rn];
                if (sum != (s32)sum) cpsr |= 0x08000000;
                res = sum;
            }
            r[rd] = (u32)res;
        } else if (opc == 2) {
            u64 acc = (((u64)r[rd] << 32) | r[rn]) + (s64)(a * b);
            r[rn] = (u32)acc;
            r[rd] = (u32)(acc >> 32);
        } else r[rd] = a * b;
        return;
    }
    // QADD QSUB QDADD QDSUB
    if ((op & 0x0F9000F0) == 0x01000050) {
        int opc = (op >> 21) & 3, rd = (op >> 12) & 15;
        s64 n = (s32)r[(op >> 16) & 15], m = (s32)r[op & 15];
        if (opc & 2) {
            n *= 2;
            if (n > INT_MAX) { n = INT_MAX; cpsr |= 0x08000000; }
            if (n < INT_MIN) { n = INT_MIN; cpsr |= 0x08000000; }
        }
        s64 res = (opc & 1) ? m - n : m + n;
        if (res > INT_MAX) { res = INT_MAX; cpsr |= 0x08000000; }
        if (res < INT_MIN) { res = INT_MIN; cpsr |= 0x08000000; }
        r[rd] = (u32)res;
        return;
    }
    // SWP / SWPB
    if ((op & 0x0FB00FF0) == 0x01000090) {
        u32 addr = r[(op >> 16) & 15];
        int rd = (op >> 12) & 15, rm = op & 15;
        if (op & (1 << 22)) { u8 t = rd8(addr); wr8(addr, r[rm]); r[rd] = t; }
        else { u32 t = ror(rd32(addr), (addr & 3) * 8); wr32(addr, r[rm]); r[rd] = t; }
        return;
    }
    // halfword / signed / doubleword transfers
    if ((op & 0x0E000090) == 0x00000090 && (op & 0x60)) {
        bool P = (op >> 24) & 1, U = (op >> 23) & 1, I = (op >> 22) & 1, W = (op >> 21) & 1, L = (op >> 20) & 1;
        int rn = (op >> 16) & 15, rd = (op >> 12) & 15, sh = (op >> 5) & 3;
        u32 off = I ? (((op >> 4) & 0xF0) | (op & 0xF)) : r[op & 15];
        u32 base = r[rn];
        u32 newbase = U ? base + off : base - off;
        u32 addr = P ? newbase : base;
        u32 val = 0;
        if (L) {
            if (sh == 1) val = rd16(addr);
            else if (sh == 2) val = (u32)(s32)(s8)rd8(addr);
            else val = (u32)(s32)(s16)rd16(addr);
        } else if (sh == 1) wr16(addr, r[rd]);
        else if (sh == 2) { r[rd] = rd32(addr); r[(rd + 1) & 15] = rd32(addr + 4); }   // LDRD
        else { wr32(addr, r[rd]); wr32(addr + 4, r[(rd + 1) & 15]); }                  // STRD
        if ((!P || W) && !(L && rn == rd)) r[rn] = newbase;
        if (L) wreg(rd, val);
        return;
    }
    // MRS
    if ((op & 0x0FBF0FFF) == 0x010F0000) {
        r[(op >> 12) & 15] = (op & (1 << 22)) ? spsr : cpsr;
        return;
    }
    // MSR
    if ((op & 0x0DB0F000) == 0x0120F000) {
        u32 val;
        if (op & (1 << 25)) val = ror(op & 0xFF, ((op >> 8) & 15) * 2);
        else val = r[op & 15];
        u32 mask = 0;
        if (op & (1 << 16)) mask |= 0x000000FF;
        if (op & (1 << 17)) mask |= 0x0000FF00;
        if (op & (1 << 18)) mask |= 0x00FF0000;
        if (op & (1 << 19)) mask |= 0xFF000000;
        if (op & (1 << 22)) spsr = (spsr & ~mask) | (val & mask);
        else {
            if ((cpsr & 0x1F) == 0x10) mask &= 0xFF000000;  // user mode can only touch flags
            setCPSR((cpsr & ~mask) | (val & mask));
        }
        return;
    }

    switch ((op >> 25) & 7) {
    case 0: case 1: dataProc(op); return;
    case 2: case 3: singleTransfer(op); return;
    case 4: blockTransfer(op); return;
    case 5: {  // B / BL
        s32 off = ((s32)(op << 8)) >> 6;
        if (op & (1 << 24)) r[14] = cur + 4;
        wreg(15, r[15] + off);
        return;
    }
    case 6: return;  // LDC/STC, nothing uses these
    case 7:
        if (op & (1 << 24)) swi((op >> 16) & 0xFF);
        else if (op & 0x10) coproc(op);
        return;
    }
}

void armStep()
{
    u32 cur = r[15];
    u32 op = rd32(cur);
    r[15] = cur + 8;  // pipeline thing, pc reads 8 ahead
    jumped = false;
#ifdef TRACE
    printf("%08X: %08X\n", cur, op);
#endif
    if ((op >> 28) == 0xF) {
        if ((op & 0x0E000000) == 0x0A000000) {  // BLX immediate
            s32 off = ((s32)(op << 8)) >> 6;
            r[14] = cur + 4;
            cpsr |= 0x20;
            wreg(15, r[15] + off + ((op >> 23) & 2));
        }
        // PLD and others: ignore
    } else if (checkCond(op >> 28)) {
        armExec(op, cur);
    }
    if (!jumped) r[15] = cur + 4;
}

// ================= thumb =================
void thumbAlu(u16 op)
{
    int rd = op & 7, rs = (op >> 3) & 7;
    u32 a = r[rd], b = r[rs], res;
    switch ((op >> 6) & 15) {
    case 0: res = a & b; r[rd] = res; setNZ(res); break;                          // AND
    case 1: res = a ^ b; r[rd] = res; setNZ(res); break;                          // EOR
    case 2: res = doShift(0, a, b & 0xFF, false); r[rd] = res; setNZ(res); setC(shc); break; // LSL
    case 3: res = doShift(1, a, b & 0xFF, false); r[rd] = res; setNZ(res); setC(shc); break; // LSR
    case 4: res = doShift(2, a, b & 0xFF, false); r[rd] = res; setNZ(res); setC(shc); break; // ASR
    case 5: r[rd] = addc(a, b, FLAG_C, true); break;                              // ADC
    case 6: r[rd] = addc(a, ~b, FLAG_C, true); break;                             // SBC
    case 7: res = doShift(3, a, b & 0xFF, false); r[rd] = res; setNZ(res); setC(shc); break; // ROR
    case 8: setNZ(a & b); break;                                                  // TST
    case 9: r[rd] = addc(0, ~b, 1, true); break;                                  // NEG
    case 10: addc(a, ~b, 1, true); break;                                         // CMP
    case 11: addc(a, b, 0, true); break;                                          // CMN
    case 12: res = a | b; r[rd] = res; setNZ(res); break;                         // ORR
    case 13: res = a * b; r[rd] = res; setNZ(res); break;                         // MUL
    case 14: res = a & ~b; r[rd] = res; setNZ(res); break;                        // BIC
    case 15: res = ~b; r[rd] = res; setNZ(res); break;                            // MVN
    }
}

void hiRegs(u16 op, u32 cur)
{
    int rd = (op & 7) | ((op >> 4) & 8), rm = (op >> 3) & 15;
    u32 v = r[rm];  // r15 is already cur+4
    switch ((op >> 8) & 3) {
    case 0: wreg(rd, r[rd] + v); break;
    case 1: addc(r[rd], ~v, 1, true); break;
    case 2: wreg(rd, v); break;
    case 3:  // BX / BLX
        if (op & 0x80) r[14] = (cur + 2) | 1;
        wregBX(15, v);
        break;
    }
}

void thumbExec(u16 op, u32 cur)
{
    switch (op >> 13) {
    case 0: {
        int rd = op & 7, rs = (op >> 3) & 7;
        if ((op >> 11) == 3) {  // add/sub register or imm3
            u32 v = (op & 0x400) ? ((op >> 6) & 7) : r[(op >> 6) & 7];
            if (op & 0x200) r[rd] = addc(r[rs], ~v, 1, true);
            else r[rd] = addc(r[rs], v, 0, true);
        } else {  // shift by imm
            r[rd] = doShift((op >> 11) & 3, r[rs], (op >> 6) & 31, true);
            setNZ(r[rd]);
            setC(shc);
        }
        return;
    }
    case 1: {  // mov/cmp/add/sub imm8
        int rd = (op >> 8) & 7;
        u32 imm = op & 0xFF;
        switch ((op >> 11) & 3) {
        case 0: r[rd] = imm; setNZ(imm); break;
        case 1: addc(r[rd], ~imm, 1, true); break;
        case 2: r[rd] = addc(r[rd], imm, 0, true); break;
        case 3: r[rd] = addc(r[rd], ~imm, 1, true); break;
        }
        return;
    }
    case 2: {
        if ((op >> 10) == 0x10) { thumbAlu(op); return; }
        if ((op >> 10) == 0x11) { hiRegs(op, cur); return; }
        if ((op >> 11) == 9) {  // ldr rd, [pc, #imm]
            u32 addr = ((cur + 4) & ~3) + (op & 0xFF) * 4;
            r[(op >> 8) & 7] = rd32(addr);
            return;
        }
        int rd = op & 7, rb = (op >> 3) & 7, ro = (op >> 6) & 7;
        u32 addr = r[rb] + r[ro];
        if (op & 0x200) {
            switch ((op >> 10) & 3) {
            case 0: wr16(addr, r[rd]); break;
            case 1: r[rd] = (s32)(s8)rd8(addr); break;
            case 2: r[rd] = rd16(addr); break;
            case 3: r[rd] = (s32)(s16)rd16(addr); break;
            }
        } else {
            switch ((op >> 10) & 3) {
            case 0: wr32(addr, r[rd]); break;
            case 1: wr8(addr, r[rd]); break;
            case 2: r[rd] = ror(rd32(addr), (addr & 3) * 8); break;
            case 3: r[rd] = rd8(addr); break;
            }
        }
        return;
    }
    case 3: {  // ldr/str with imm5
        int rd = op & 7, rb = (op >> 3) & 7;
        u32 off = (op >> 6) & 31;
        bool L = op & 0x800;
        if (op & 0x1000) {
            u32 addr = r[rb] + off;
            if (L) r[rd] = rd8(addr); else wr8(addr, r[rd]);
        } else {
            u32 addr = r[rb] + off * 4;
            if (L) r[rd] = ror(rd32(addr), (addr & 3) * 8); else wr32(addr, r[rd]);
        }
        return;
    }
    case 4: {
        if (op & 0x1000) {  // sp relative
            int rd = (op >> 8) & 7;
            u32 addr = r[13] + (op & 0xFF) * 4;
            if (op & 0x800) r[rd] = rd32(addr); else wr32(addr, r[rd]);
        } else {  // ldrh/strh imm
            int rd = op & 7, rb = (op >> 3) & 7;
            u32 addr = r[rb] + ((op >> 6) & 31) * 2;
            if (op & 0x800) r[rd] = rd16(addr); else wr16(addr, r[rd]);
        }
        return;
    }
    case 5: {
        if (!(op & 0x1000)) {  // add rd, pc/sp, #imm
            int rd = (op >> 8) & 7;
            u32 imm = (op & 0xFF) * 4;
            r[rd] = (op & 0x800) ? r[13] + imm : ((cur + 4) & ~3) + imm;
            return;
        }
        if ((op & 0xFF00) == 0xB000) {  // add sp, #+-imm
            u32 imm = (op & 0x7F) * 4;
            if (op & 0x80) r[13] -= imm; else r[13] += imm;
            return;
        }
        if ((op & 0x0600) == 0x0400) {  // push / pop
            bool R = op & 0x100;
            u32 list = op & 0xFF;
            if (!(op & 0x800)) {
                int n = R ? 1 : 0;
                for (int i = 0; i < 8; i++) if (list & (1 << i)) n++;
                u32 addr = r[13] - n * 4;
                r[13] = addr;
                for (int i = 0; i < 8; i++) if (list & (1 << i)) { wr32(addr, r[i]); addr += 4; }
                if (R) wr32(addr, r[14]);
            } else {
                u32 addr = r[13];
                for (int i = 0; i < 8; i++) if (list & (1 << i)) { r[i] = rd32(addr); addr += 4; }
                if (R) {
                    u32 v = rd32(addr);
                    addr += 4;
                    r[13] = addr;
                    wregBX(15, v);
                } else r[13] = addr;
            }
            return;
        }
        printf("weird thumb op %04X at %08X\n", op, cur);
        return;
    }
    case 6: {
        if (!(op & 0x1000)) {  // ldmia/stmia
            int rb = (op >> 8) & 7;
            u32 list = op & 0xFF, addr = r[rb];
            for (int i = 0; i < 8; i++) {
                if (!(list & (1 << i))) continue;
                if (op & 0x800) r[i] = rd32(addr); else wr32(addr, r[i]);
                addr += 4;
            }
            if (!((op & 0x800) && (list & (1 << rb)))) r[rb] = addr;
            return;
        }
        int cc = (op >> 8) & 15;
        if (cc == 15) { swi(op & 0xFF); return; }
        if (cc == 14) return;  // undefined
        if (checkCond(cc)) wreg(15, cur + 4 + (s32)(s8)(op & 0xFF) * 2);
        return;
    }
    case 7: {
        u32 imm = op & 0x7FF;
        switch ((op >> 11) & 3) {
        case 0: wreg(15, cur + 4 + (((s32)(imm << 21)) >> 20)); break;  // B
        case 1: {  // BLX suffix (goes to arm)
            u32 t = r[14] + (imm << 1);
            r[14] = (cur + 2) | 1;
            cpsr &= ~0x20;
            wreg(15, t);
            break;
        }
        case 2: r[14] = cur + 4 + (((s32)(imm << 21)) >> 9); break;  // BL first half
        case 3: {  // BL second half
            u32 t = r[14] + (imm << 1);
            r[14] = (cur + 2) | 1;
            wreg(15, t);
            break;
        }
        }
        return;
    }
    }
}

void thumbStep()
{
    u32 cur = r[15];
    u16 op = rd16(cur);
    r[15] = cur + 4;
    jumped = false;
#ifdef TRACE
    printf("%08X: %04X (thumb)\n", cur, op);
#endif
    thumbExec(op, cur);
    if (!jumped) r[15] = cur + 2;
}


int irqCount[2][32];  // debug: how many times each irq was taken

void enterIrq()
{
    for (int i = 0; i < 32; i++) if (c->ie & c->iflag & (1u << i)) irqCount[c->num == 7][i]++;
    u32 old = cpsr;
    u32 ret = r[15] + 4;
    setCPSR((old & ~0x3F) | 0x92);  // irq mode, irqs off, arm state
    spsr = old;
    r[14] = ret;
    r[15] = c->num == 9 ? 0xFFFF0018 : 0x18;
}

void cpuStep()
{
    if (halted) {
        if (c->ie & c->iflag) halted = false;
        else return;
    }
    if (c->ime && (c->ie & c->iflag) && !(cpsr & 0x80)) enterIrq();
    if (c->waiting && (cpsr & 0x1F) != 0x12) {  // inside IntrWait
        u32 flagAddr = c->num == 9 ? dtcmBase + 0x3FF8 : 0x0380FFF8;
        u32 f = rd32(flagAddr);
        if (f & c->waitMask) { wr32(flagAddr, f & ~c->waitMask); c->waiting = false; }
        else { halted = true; return; }
    }
    if (THUMB) thumbStep(); else armStep();
}

void cpuReset(Cpu* cp, u32 entry)
{
    Cpu* save = c;
    c = cp;
    cpsr = 0x1F;
    setCPSR(0x13); r[13] = cp->num == 9 ? 0x03003FC0 : 0x0380FFC0;  // svc
    setCPSR(0x12); r[13] = cp->num == 9 ? 0x03003F80 : 0x0380FF80;  // irq
    setCPSR(0x1F); r[13] = cp->num == 9 ? 0x03002F7C : 0x0380FD80;  // sys
    r[12] = r[14] = r[15] = entry;
    c = save;
}
