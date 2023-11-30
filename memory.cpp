// memory map + io registers for both cpus
// (dma, timers, ipc, cart, save chip, spi, rtc are all in here too, it got big)
#include "nds.h"
#include <time.h>

u8 ram[4 << 20], wram[32 << 10], wram7[64 << 10], itcm[32 << 10], dtcm[16 << 10];
u8 pal[2048], oam[2048];
u8 vram[0xA4000];          // all 9 banks back to back (same layout as LCDC mode)
u8 io9[0x2000], io7[0x2000];
u8 bios9[0x1000], bios7[0x4000];  // not the real bios, just a tiny irq handler (see makeBios)
u32 dtcmBase = 0x03000000;
u8* rom; u32 romSize;
u16 keys = 0x3FF, extKeys = 0x7F;
int touchX = -1, touchY = -1;
int vcount;
int frameNum;
bool inHblank;

// vram mapping, 16kb pages
u8 *bgA[32], *objA[16], *bgB[8], *objB[8], *arm7v[16], *texSlot[32], *texPal[6];
u8 *bgAext[4], *objAext, *bgBext[4], *objBext;

static u32 get32(u8* p) { u32 v; memcpy(&v, p, 4); return v; }
static Cpu* other() { return c == &cpu9 ? &cpu7 : &cpu9; }

void irq(Cpu* cp, int bit) { cp->iflag |= 1u << bit; }

// ---------------- vram banks ----------------
static const u32 bankOff[9] = { 0, 0x20000, 0x40000, 0x60000, 0x80000, 0x90000, 0x94000, 0x98000, 0xA0000 };

static void mapIt(u8** t, int start, int max, u8* p, int n)
{
    for (int i = 0; i < n; i++)
        if (start + i < max) t[start + i] = p + i * 0x4000;
}

void remapVram()
{
    memset(bgA, 0, sizeof bgA); memset(objA, 0, sizeof objA);
    memset(bgB, 0, sizeof bgB); memset(objB, 0, sizeof objB);
    memset(arm7v, 0, sizeof arm7v); memset(texSlot, 0, sizeof texSlot); memset(texPal, 0, sizeof texPal);
    memset(bgAext, 0, sizeof bgAext); memset(bgBext, 0, sizeof bgBext);
    objAext = objBext = NULL;
    for (int b = 0; b < 9; b++) {
        u8 cnt = io9[0x240 + b + (b >= 7 ? 1 : 0)];  // 0x247 is wramcnt so H,I are shifted
        if (!(cnt & 0x80)) continue;
        int mst = cnt & 7, ofs = (cnt >> 3) & 3;
        u8* p = vram + bankOff[b];
        switch (b) {
        case 0: case 1: case 2: case 3:
            if (b < 2) mst &= 3;
            if (mst == 1) mapIt(bgA, ofs * 8, 32, p, 8);
            else if (mst == 2) { if (b < 2) mapIt(objA, (ofs & 1) * 8, 16, p, 8); else mapIt(arm7v, (ofs & 1) * 8, 16, p, 8); }
            else if (mst == 3) mapIt(texSlot, ofs * 8, 32, p, 8);
            else if (mst == 4) { if (b == 2) mapIt(bgB, 0, 8, p, 8); else if (b == 3) mapIt(objB, 0, 8, p, 8); }
            break;
        case 4:  // E 64k
            if (mst == 1) mapIt(bgA, 0, 32, p, 4);
            else if (mst == 2) mapIt(objA, 0, 16, p, 4);
            else if (mst == 3) mapIt(texPal, 0, 6, p, 4);
            else if (mst == 4) for (int i = 0; i < 4; i++) bgAext[i] = p + i * 0x2000;
            break;
        case 5: case 6: {  // F G 16k
            int pg = (ofs & 1) + (ofs >> 1) * 4;
            if (mst == 1) mapIt(bgA, pg, 32, p, 1);
            else if (mst == 2) mapIt(objA, pg, 16, p, 1);
            else if (mst == 3) mapIt(texPal, pg, 6, p, 1);
            else if (mst == 4) { int s = (ofs & 1) * 2; bgAext[s] = p; bgAext[s + 1] = p + 0x2000; }
            else if (mst == 5) objAext = p;
            break;
        }
        case 7:  // H 32k
            if (mst == 1) mapIt(bgB, 0, 8, p, 2);
            else if (mst == 2) for (int i = 0; i < 4; i++) bgBext[i] = p + i * 0x2000;
            break;
        case 8:  // I 16k
            if (mst == 1) mapIt(bgB, 2, 8, p, 1);
            else if (mst == 2) mapIt(objB, 0, 8, p, 1);
            else if (mst == 3) objBext = p;
            break;
        }
    }
}

static u8* vramPtr(u32 a)
{
    u8* p = NULL;
    switch ((a >> 21) & 7) {
    case 0: p = bgA[(a >> 14) & 31]; break;
    case 1: p = bgB[(a >> 14) & 7]; break;
    case 2: p = objA[(a >> 14) & 15]; break;
    case 3: p = objB[(a >> 14) & 7]; break;
    default: { u32 off = a & 0xFFFFF; return off < sizeof vram ? vram + off : NULL; }  // LCDC
    }
    return p ? p + (a & 0x3FFF) : NULL;
}

static u8* memPtr(u32 a)
{
    if (c->num == 9) {
        if (a < 0x02000000) return &itcm[a & 0x7FFF];
        if ((a & 0xFFFFC000) == dtcmBase) return &dtcm[a & 0x3FFF];
        switch (a >> 24) {
        case 0x02: return &ram[a & 0x3FFFFF];
        case 0x03: {
            int w = io9[0x247] & 3;
            if (w == 0) return &wram[a & 0x7FFF];
            if (w == 1) return &wram[0x4000 + (a & 0x3FFF)];
            if (w == 2) return &wram[a & 0x3FFF];
            return NULL;
        }
        case 0x05: return &pal[a & 0x7FF];
        case 0x06: return vramPtr(a);
        case 0x07: return &oam[a & 0x7FF];
        case 0xFF: return &bios9[a & 0xFFF];
        }
    } else {
        switch (a >> 24) {
        case 0x00: return a < 0x4000 ? &bios7[a] : NULL;
        case 0x02: return &ram[a & 0x3FFFFF];
        case 0x03: {
            if (a >= 0x03800000) return &wram7[a & 0xFFFF];
            int w = io9[0x247] & 3;
            if (w == 0) return &wram7[a & 0xFFFF];
            if (w == 1) return &wram[a & 0x3FFF];
            if (w == 2) return &wram[0x4000 + (a & 0x3FFF)];
            return &wram[a & 0x7FFF];
        }
        case 0x06: { u8* p = arm7v[(a >> 14) & 15]; return p ? p + (a & 0x3FFF) : NULL; }
        }
    }
    return NULL;
}

// ---------------- timers ----------------
void tickTimers(Cpu* cp, int cyc)
{
    static const int shifts[4] = { 0, 6, 8, 10 };
    bool prevOverflow = false;
    for (int i = 0; i < 4; i++) {
        u16 cnt = cp->tmCnt[i];
        bool of = false;
        if (cnt & 0x80) {
            if ((cnt & 4) && i > 0) {  // count up mode
                if (prevOverflow && ++cp->tmCount[i] == 0) of = true;
            } else {
                cp->tmSub[i] += cyc;
                u32 ticks = cp->tmSub[i] >> shifts[cnt & 3];
                cp->tmSub[i] -= ticks << shifts[cnt & 3];
                while (ticks) {
                    u32 left = 0x10000 - cp->tmCount[i];
                    if (ticks >= left) { ticks -= left; cp->tmCount[i] = cp->tmReload[i]; of = true; }
                    else { cp->tmCount[i] += ticks; ticks = 0; }
                }
            }
            if (of) {
                if ((cnt & 4) && i > 0) cp->tmCount[i] = cp->tmReload[i];
                if (cnt & 0x40) irq(cp, 3 + i);
            }
        }
        prevOverflow = of;
    }
}

// ---------------- dma ----------------
static int dmaMode(Cpu* cp, int ch)
{
    u32 cnt = cp->dmaCnt[ch];
    if (cp->num == 9) return (cnt >> 27) & 7;
    int m = (cnt >> 28) & 3;   // arm7: 0 now, 1 vblank, 2 cart, 3 wifi
    return m == 2 ? 5 : m == 3 ? 8 : m;
}

static void runDma(Cpu* cp, int ch)
{
    Cpu* save = c;
    c = cp;
    u8* io = cp->num == 9 ? io9 : io7;
    u32 cnt = cp->dmaCnt[ch];
    u32 n = cnt & (cp->num == 9 ? 0x1FFFFF : (ch == 3 ? 0xFFFF : 0x3FFF));
    if (n == 0) n = cp->num == 9 ? 0x200000 : (ch == 3 ? 0x10000 : 0x4000);
    bool w32 = cnt & (1 << 26);
    int sz = w32 ? 4 : 2;
    int dctl = (cnt >> 21) & 3, sctl = (cnt >> 23) & 3;
    u32 s = cp->dmaCurSrc[ch], d = cp->dmaCurDst[ch];
    for (u32 i = 0; i < n; i++) {
        if (w32) wr32(d, rd32(s)); else wr16(d, rd16(s));
        if (sctl == 0) s += sz; else if (sctl == 1) s -= sz;
        if (dctl == 0 || dctl == 3) d += sz; else if (dctl == 1) d -= sz;
    }
    cp->dmaCurSrc[ch] = s;
    cp->dmaCurDst[ch] = d;
    if ((cnt & (1 << 25)) && dmaMode(cp, ch) != 0) {
        if (dctl == 3) cp->dmaCurDst[ch] = get32(&io[0xB4 + ch * 12]);
    } else {
        cp->dmaCnt[ch] &= ~0x80000000;
        io[0xBB + ch * 12] &= 0x7F;
    }
    if (cnt & (1 << 30)) irq(cp, 8 + ch);
    c = save;
}

void dmaTrigger(Cpu* cp, int mode)
{
    for (int ch = 0; ch < 4; ch++)
        if ((cp->dmaCnt[ch] & 0x80000000) && dmaMode(cp, ch) == mode) runDma(cp, ch);
}

static void cartDmaKick();
static void dmaWritten(int ch)
{
    u8* io = c->num == 9 ? io9 : io7;
    u32 cnt = get32(&io[0xB8 + ch * 12]);
    bool was = c->dmaCnt[ch] & 0x80000000;
    c->dmaCnt[ch] = cnt;
    if (!(cnt & 0x80000000)) return;
    if (!was) {
        c->dmaCurSrc[ch] = get32(&io[0xB0 + ch * 12]);
        c->dmaCurDst[ch] = get32(&io[0xB4 + ch * 12]);
        int m = dmaMode(c, ch);
        if (m == 0 || m == 7) runDma(c, ch);  // 7 = geometry fifo, we have no real fifo so just do it all now
        if (m == 5) cartDmaKick();
    }
}

// ---------------- ipc ----------------
static u16 fifoCntRead()
{
    Cpu* o = other();
    u16 v = c->fifoCnt & 0xC404;
    if (o->fifoLen == 0) v |= 1;
    if (o->fifoLen == 16) v |= 2;
    if (c->fifoLen == 0) v |= 0x100;
    if (c->fifoLen == 16) v |= 0x200;
    return v;
}

static void fifoCntWrite(u16 v)
{
    Cpu* o = other();
    if (v & 8) o->fifoLen = 0;
    if (v & 0x4000) c->fifoCnt &= ~0x4000;
    u16 old = c->fifoCnt;
    c->fifoCnt = (c->fifoCnt & 0x4000) | (v & 0x8404);
    if ((v & 4) && !(old & 4) && o->fifoLen == 0) irq(c, 17);
    if ((v & 0x400) && !(old & 0x400) && c->fifoLen > 0) irq(c, 18);
}

static void fifoSend(u32 v)
{
    Cpu* o = other();
    if (!(c->fifoCnt & 0x8000)) return;
    if (o->fifoLen == 16) { c->fifoCnt |= 0x4000; return; }
    o->fifo[o->fifoLen++] = v;
    static int logged = 0;
    if (getenv("NDSFIFO") && logged < 400) { logged++; printf("fifo arm%d->: %08X (vcount %d)\n", c->num, v, vcount); }
    if (o->fifoLen == 1 && (o->fifoCnt & 0x400)) irq(o, 18);
}

static u32 fifoRecv()
{
    if (c->fifoLen == 0) { c->fifoCnt |= 0x4000; return c->fifoLast; }
    u32 v = c->fifo[0];
    if (c->fifoCnt & 0x8000) {
        c->fifoLen--;
        memmove(c->fifo, c->fifo + 1, c->fifoLen * 4);
        c->fifoLast = v;
        if (c->fifoLen == 0 && (other()->fifoCnt & 4)) irq(other(), 17);
    }
    return v;
}

// ---------------- cartridge ----------------
u16 auxCnt; u8 auxData; u32 romCtrl;
u8 cartCmd[8]; u32 cartAddr; int cartLeft;

static Cpu* cartCpu = &cpu9;  // whoever started the last transfer
static Cpu* cartOwner() { return cartCpu; }

static void cartDone()
{
    romCtrl &= ~0x80800000;
    if (auxCnt & 0x4000) irq(cartOwner(), 19);
}

static u32 cartReadData()
{
    if (cartLeft <= 0) return 0xFFFFFFFF;
    u32 v = 0xFFFFFFFF;
    if (cartCmd[0] == 0xB7) {
        u32 ad = cartAddr % romSize;
        if (ad < 0x8000) ad = 0x8000 + (ad & 0x1FF);  // secure area cant be read like this
        memcpy(&v, rom + ad, 4);
        cartAddr += 4;
    } else if (cartCmd[0] == 0xB8 || cartCmd[0] == 0x90) {
        v = (((romSize >> 20) - 1) << 8) | 0xC2;  // chip id
    } else if (cartCmd[0] == 0x00) {
        memcpy(&v, rom + (cartAddr & 0xFFF), 4);
        cartAddr += 4;
    }
    cartLeft -= 4;
    if (cartLeft <= 0) cartDone();
    return v;
}

// if a dma is waiting for the cart let it do the copying
// (called when a transfer starts AND when a cart dma gets turned on, games do it in either order)
static void cartDmaKick()
{
    Cpu* o = cartOwner();
    for (int guard = 0; cartLeft > 0 && guard < 10000; guard++) {
        int ch;
        for (ch = 0; ch < 4; ch++)
            if ((o->dmaCnt[ch] & 0x80000000) && dmaMode(o, ch) == 5) break;
        if (ch == 4) break;
        runDma(o, ch);
    }
}

static void cartStart()
{
    u8* io = c->num == 9 ? io9 : io7;
    memcpy(cartCmd, &io[0x1A8], 8);
    cartCpu = c;
    int bs = (romCtrl >> 24) & 7;
    cartLeft = bs == 0 ? 0 : bs == 7 ? 4 : (0x100 << bs);
    cartAddr = (cartCmd[1] << 24) | (cartCmd[2] << 16) | (cartCmd[3] << 8) | cartCmd[4];
    if (cartLeft == 0) { cartDone(); return; }
    romCtrl |= 0x00800000;  // data ready
    cartDmaKick();
}

// flash chips (the save chip and the firmware are both spi flash, same commands)
struct Flash {
    u8* mem; u32 size;
    int pos; u8 cmd; u32 addr;
    bool wel, dirty;
};
u8 saveMem[0x40000];  // 256k flash, thats what this game uses I think
u8 fw[0x40000];
Flash saveChip = { saveMem, sizeof saveMem };
Flash fwChip = { fw, sizeof fw };
char savePath[600];

static u8 flashXfer(Flash& f, u8 b)
{
    u8 out = 0xFF;
    if (f.pos == 0) {
        f.cmd = b;
        f.addr = 0;
        if (b == 0x06) f.wel = true;
        if (b == 0x04) f.wel = false;
    } else {
        switch (f.cmd) {
        case 0x05: out = f.wel ? 2 : 0; break;
        case 0x9F: out = f.pos == 1 ? 0x20 : f.pos == 2 ? 0x40 : 0x12; break;
        case 0x03: case 0x0B: case 0x02: case 0x0A: case 0xDB: case 0xD8:
            if (f.pos <= 3) {
                f.addr = (f.addr << 8) | b;
                if (f.pos == 3 && f.cmd == 0xDB) { memset(&f.mem[f.addr & (f.size - 256)], 0xFF, 256); f.dirty = true; }
                if (f.pos == 3 && f.cmd == 0xD8) { memset(&f.mem[f.addr & (f.size - 0x10000)], 0xFF, 0x10000); f.dirty = true; }
            } else if (f.cmd == 0x0B && f.pos == 4) {
                // dummy byte
            } else if (f.cmd == 0x03 || f.cmd == 0x0B) {
                out = f.mem[f.addr % f.size];
                f.addr++;
            } else if (f.cmd == 0x02 || f.cmd == 0x0A) {
                f.mem[f.addr % f.size] = b;
                f.addr++;
                f.dirty = true;
            }
            break;
        }
    }
    f.pos++;
    return out;
}

// call when chip select goes away
static void flashRelease(Flash& f)
{
    if (f.pos > 0 && (f.cmd == 0x02 || f.cmd == 0x0A || f.cmd == 0xDB || f.cmd == 0xD8)) f.wel = false;
    f.pos = 0;
}

void loadSave(const char* name)
{
    snprintf(savePath, sizeof savePath, "%s", name);
    memset(saveMem, 0xFF, sizeof saveMem);
    FILE* f = fopen(savePath, "rb");
    if (f) { fread(saveMem, 1, sizeof saveMem, f); fclose(f); printf("loaded save %s\n", savePath); }
}

void saveFlush()
{
    if (!saveChip.dirty) return;
    FILE* f = fopen(savePath, "wb");
    if (f) { fwrite(saveMem, 1, sizeof saveMem, f); fclose(f); }
    saveChip.dirty = false;
}

// ---------------- spi: firmware, touchscreen, power (arm7) ----------------
u16 spiCnt; u8 spiData;
int tscPos; u16 tscVal;

u16 crc16(u16 crc, u8* p, int len)
{
    static const u16 val[8] = { 0xC0C1, 0xC181, 0xC301, 0xC601, 0xCC01, 0xD801, 0xF001, 0xA001 };
    for (int i = 0; i < len; i++) {
        crc ^= p[i];
        for (int j = 0; j < 8; j++) {
            bool carry = crc & 1;
            crc >>= 1;
            if (carry) crc ^= val[j] << (7 - j);
        }
    }
    return crc;
}

// we dont have a real firmware dump so make a fake one with just the user settings
void makeFirmware()
{
    memset(fw, 0xFF, sizeof fw);
    memset(fw, 0, 0x200);
    fw[0x08] = 'M'; fw[0x09] = 'A'; fw[0x0A] = 'C'; fw[0x0B] = 'P';
    fw[0x20] = 0xC0; fw[0x21] = 0x7F;  // user settings at 0x7FC0*8 = 0x3FE00
    fw[0x2C] = 0x38; fw[0x2D] = 0x01;  // wifi config length
    fw[0x36] = 0x00; fw[0x37] = 0x09; fw[0x38] = 0xBF;  // mac address (made up)
    u16 wcrc = crc16(0, &fw[0x2C], 0x138);
    fw[0x2A] = wcrc & 0xFF; fw[0x2B] = wcrc >> 8;

    u8* u = &fw[0x3FE00];
    memset(u, 0, 0x100);
    u[0x00] = 5;      // version
    u[0x02] = 0;      // favorite color
    u[0x03] = 1; u[0x04] = 1;  // birthday
    const char* name = "Player";
    for (int i = 0; name[i]; i++) { u[0x06 + i * 2] = name[i]; u[0x1A] = i + 1; }
    // touch calibration: adc = 0x200 + (scr - 0x20) * 16 for x, * 12 for y
    u[0x58] = 0x00; u[0x59] = 0x02; u[0x5A] = 0x00; u[0x5B] = 0x02; u[0x5C] = 0x20; u[0x5D] = 0x20;
    u[0x5E] = 0x00; u[0x5F] = 0x0E; u[0x60] = 0x00; u[0x61] = 0x08; u[0x62] = 0xE0; u[0x63] = 0xA0;
    u[0x64] = 0x01;   // language english
    u[0x70] = 1;      // update counter
    u16 crc = crc16(0xFFFF, u, 0x70);
    u[0x72] = crc & 0xFF; u[0x73] = crc >> 8;
    memcpy(&fw[0x3FF00], u, 0x100);
    fw[0x3FF70] = 0;
    // the bios/firmware normally copies this to ram for the game
    for (int i = 0; i < 0x70; i++) ram[0x3FFC80 + i] = u[i];
}

static void spiWrite(u8 b)
{
    int dev = (spiCnt >> 8) & 3;
    u8 out = 0;
    if (dev == 1) out = flashXfer(fwChip, b);
    else if (dev == 2) {  // touchscreen
        if (tscPos == 1) out = (tscVal >> 5) & 0xFF;
        else if (tscPos == 2) out = (tscVal << 3) & 0xFF;
        tscPos++;
        if (b & 0x80) {
            int ch = (b >> 4) & 7;
            int ax = 0, ay = 0xFFF;
            if (touchX >= 0) { ax = 0x200 + (touchX - 0x20) * 16; ay = 0x200 + (touchY - 0x20) * 12; }
            tscVal = ch == 1 ? ay : ch == 5 ? ax : 0;
            tscPos = 1;
        }
    }
    spiData = out;
    if (getenv("NDSSPI") && dev != 1) printf("spi dev%d cnt=%04X in=%02X out=%02X touch=%d,%d\n", dev, spiCnt, b, out, touchX, touchY);
    if (!(spiCnt & 0x800) && dev == 1) flashRelease(fwChip);
    if (spiCnt & 0x4000) irq(&cpu7, 23);
}

// ---------------- rtc (arm7) ----------------
u8 rtcIO, rtcIn, rtcCmd, rtcStat1 = 0x02, rtcStat2;
int rtcBit, rtcByteIdx, rtcOutPos;
u8 rtcOut[8];

static u8 bcd(int v) { return ((v / 10) << 4) | (v % 10); }

static void rtcByteIn(u8 b)
{
    if (getenv("NDSRTC")) printf("rtc byte %d: %02X\n", rtcByteIdx, b);
    if (rtcByteIdx == 0) {
        // command is 0110 RRR W sent msb first, but we collect bits lsb first, so flip it
        if ((b & 0x0F) == 0x06) {
            rtcCmd = 0;
            for (int i = 0; i < 8; i++) if (b & (1 << i)) rtcCmd |= 0x80 >> i;
        } else if ((b & 0xF0) == 0x60) rtcCmd = b;
        else rtcCmd = 0;
        int reg = (rtcCmd >> 1) & 7;
        if (rtcCmd & 1) {  // read
            memset(rtcOut, 0, 8);
            rtcOutPos = 0;
            time_t t = time(NULL);
            if (getenv("NDSFAKETIME")) t = 1167652800 + frameNum / 60;  // fixed clock for testing (jan 1 2007 noon-ish)
            struct tm* tm = localtime(&t);
            u8 hr = (rtcStat1 & 2) ? bcd(tm->tm_hour) : bcd(tm->tm_hour % 12);
            if (tm->tm_hour >= 12) hr |= 0x40;
            if (reg == 0) rtcOut[0] = rtcStat1;
            else if (reg == 1) rtcOut[0] = rtcStat2;
            else if (reg == 2) {
                rtcOut[0] = bcd(tm->tm_year % 100); rtcOut[1] = bcd(tm->tm_mon + 1); rtcOut[2] = bcd(tm->tm_mday);
                rtcOut[3] = bcd(tm->tm_wday); rtcOut[4] = hr; rtcOut[5] = bcd(tm->tm_min); rtcOut[6] = bcd(tm->tm_sec);
            } else if (reg == 3) {
                rtcOut[0] = hr; rtcOut[1] = bcd(tm->tm_min); rtcOut[2] = bcd(tm->tm_sec);
            }
        }
    } else {
        int reg = (rtcCmd >> 1) & 7;
        if (reg == 0 && rtcByteIdx == 1) rtcStat1 = (rtcStat1 & 0xF0) | (b & 0x0E);
        if (reg == 1 && rtcByteIdx == 1) rtcStat2 = b;
    }
    rtcByteIdx++;
}

static void rtcWrite(u8 v)
{
    u8 old = rtcIO;
    rtcIO = (v & 0xFE) | ((v & 0x10) ? (v & 1) : (rtcIO & 1));
    if (!(v & 4) || !(old & 4)) { rtcByteIdx = 0; rtcBit = 0; rtcIn = 0; return; }
    if (!(old & 2) && (v & 2)) {  // clock rising edge
        if (v & 0x10) {
            rtcIn |= (v & 1) << rtcBit;
            if (++rtcBit == 8) { rtcByteIn(rtcIn); rtcBit = 0; rtcIn = 0; }
        } else {
            int byte = rtcOutPos >> 3;
            int bit = byte < 8 ? (rtcOut[byte] >> (rtcOutPos & 7)) & 1 : 0;
            rtcIO = (rtcIO & ~1) | bit;
            rtcOutPos++;
        }
    }
}

// ---------------- io registers ----------------
void mathStuff(u32 adr);
void affineWritten(int eng, int bg);
u32 ioRead32(u32 a);

u16 ioRead16(u32 a)
{
    u8* io = c->num == 9 ? io9 : io7;
    u32 o = a & 0xFFFFFF;
    if (a >= 0x04100000) { u32 v = ioRead32(a & ~3); return (a & 2) ? v >> 16 : v; }
    if (o >= 0x2000) return 0;
    if (c->num == 9 && o >= 0x600 && o < 0x6A4) { u32 v = gxRead(a & ~3); return (a & 2) ? v >> 16 : v; }
    switch (o) {
    case 0x004: {
        u16 v = (io[4] | (io[5] << 8)) & ~7;
        if (vcount >= 192 && vcount < 262) v |= 1;
        if (inHblank) v |= 2;
        if (vcount == ((v >> 8) | ((v & 0x80) << 1))) v |= 4;
        return v;
    }
    case 0x006: return vcount;
    case 0x100: case 0x104: case 0x108: case 0x10C: return c->tmCount[(o - 0x100) / 4];
    case 0x102: case 0x106: case 0x10A: case 0x10E: return c->tmCnt[(o - 0x102) / 4];
    case 0x130: return keys;
    case 0x136: return c->num == 7 ? extKeys : 0;
    case 0x138: return c->num == 7 ? rtcIO : 0;
    case 0x180: return (c->ipcSync & 0x4F00) | ((other()->ipcSync >> 8) & 0xF);
    case 0x184: return fifoCntRead();
    case 0x1A0: return auxCnt;
    case 0x1A2: return auxData;
    case 0x1A4: return romCtrl & 0xFFFF;
    case 0x1A6: return romCtrl >> 16;
    case 0x1C0: return c->num == 7 ? spiCnt & ~0x80 : 0;
    case 0x1C2: return c->num == 7 ? spiData : 0;
    case 0x204: return io9[0x204] | (io9[0x205] << 8);
    case 0x208: return c->ime;
    case 0x210: return c->ie & 0xFFFF;
    case 0x212: return c->ie >> 16;
    case 0x214: return c->iflag & 0xFFFF;
    case 0x216: return c->iflag >> 16;
    case 0x240:
        if (c->num == 7) {  // vramstat + wramstat
            u16 v = 0;
            if ((io9[0x242] & 0x87) == 0x82) v |= 1;
            if ((io9[0x243] & 0x87) == 0x82) v |= 2;
            return v | ((io9[0x247] & 3) << 8);
        }
        break;
    }
    return io[o] | (io[o + 1] << 8);
}

u32 ioRead32(u32 a)
{
    u32 o = a & 0xFFFFFF;
    if (a == 0x04100000) return fifoRecv();
    if (a == 0x04100010) return cartReadData();
    if (a >= 0x04100000) return 0;
    if (c->num == 9 && o >= 0x600 && o < 0x6A4) return gxRead(a);
    if (o == 0x210) return c->ie;
    if (o == 0x214) return c->iflag;
    return ioRead16(a) | ((u32)ioRead16(a + 2) << 16);
}

void ioWrite16(u32 a, u16 v)
{
    u8* io = c->num == 9 ? io9 : io7;
    u32 o = a & 0xFFFFFF;
    if (o >= 0x2000) return;
    switch (o) {
    case 0x004: io[4] = (io[4] & 7) | (v & 0xB8); io[5] = v >> 8; return;
    case 0x006: case 0x130: return;
    case 0x100: case 0x104: case 0x108: case 0x10C: c->tmReload[(o - 0x100) / 4] = v; return;
    case 0x102: case 0x106: case 0x10A: case 0x10E: {
        int i = (o - 0x102) / 4;
        if (!(c->tmCnt[i] & 0x80) && (v & 0x80)) { c->tmCount[i] = c->tmReload[i]; c->tmSub[i] = 0; }
        c->tmCnt[i] = v;
        return;
    }
    case 0x138: if (c->num == 7) rtcWrite(v & 0xFF); return;
    case 0x180:
        c->ipcSync = v & 0x4F00;
        if ((v & 0x2000) && (other()->ipcSync & 0x4000)) irq(other(), 16);
        return;
    case 0x184: fifoCntWrite(v); return;
    case 0x1A0: auxCnt = v; return;
    case 0x1A2: auxData = flashXfer(saveChip, v & 0xFF); if (!(auxCnt & 0x40)) flashRelease(saveChip); return;
    case 0x1A4: romCtrl = (romCtrl & 0xFFFF0000) | v; return;
    case 0x1A6:
        romCtrl = (romCtrl & 0x0080FFFF) | ((u32)(v & 0xFF7F) << 16);
        if (v & 0x8000) cartStart();
        return;
    case 0x1C0: if (c->num == 7) spiCnt = v; return;
    case 0x1C2: if (c->num == 7) spiWrite(v & 0xFF); return;
    case 0x208: c->ime = v & 1; return;
    case 0x210: c->ie = (c->ie & 0xFFFF0000) | v; return;
    case 0x212: c->ie = (c->ie & 0xFFFF) | ((u32)v << 16); return;
    case 0x214: c->iflag &= ~(u32)v; return;
    case 0x216: c->iflag &= ~((u32)v << 16); return;
    }
    io[o] = v & 0xFF;
    io[o + 1] = v >> 8;
    if (o == 0x0BA || o == 0x0C6 || o == 0x0D2 || o == 0x0DE) dmaWritten((o - 0x0BA) / 12);
    if (c->num == 9) {
        if (o >= 0x240 && o < 0x24A) remapVram();
        if (o >= 0x280 && o < 0x2C0) mathStuff(o);
        if ((o & 0xFFF) >= 0x28 && (o & 0xFFF) < 0x40) affineWritten(o >> 12, (o & 0xFFF) >= 0x38);
    }
}

void ioWrite32(u32 a, u32 v)
{
    u32 o = a & 0xFFFFFF;
    if (o == 0x188) { fifoSend(v); return; }
    if (a >= 0x04100000) return;
    if (c->num == 9 && o >= 0x400 && o < 0x604) { gxWrite(a, v); return; }
    if (o == 0x210) { c->ie = v; return; }
    if (o == 0x214) { c->iflag &= ~v; return; }
    if (o == 0x1A4) { romCtrl = (romCtrl & 0x00800000) | (v & 0xFF7FFFFF); if (v & 0x80000000) cartStart(); return; }
    ioWrite16(a, v & 0xFFFF);
    ioWrite16(a + 2, v >> 16);
}

void ioWrite8(u32 a, u8 v)
{
    u32 o = a & 0xFFFFFF;
    if (o >= 0x214 && o < 0x218) { c->iflag &= ~((u32)v << ((o & 3) * 8)); return; }
    if (o == 0x301) {  // HALTCNT
        if (c->num == 7 && (v & 0xC0) == 0x80) c->halted = true;
        return;
    }
    if (o == 0x1A2) { ioWrite16(a, v); return; }
    u16 old = ioRead16(a & ~1);
    if (o == 0x1A6 || o == 0x1A7) old &= 0x7FFF;
    if (a & 1) ioWrite16(a & ~1, (old & 0xFF) | (v << 8));
    else ioWrite16(a, (old & 0xFF00) | v);
}

// hardware divider + sqrt (arm9)
static s64 io64(int off) { s64 v; memcpy(&v, &io9[off], 8); return v; }
static void setio64(int off, s64 v) { memcpy(&io9[off], &v, 8); }

void mathStuff(u32 adr)
{
    if (adr < 0x2B0) {
        int mode = io9[0x280] & 3;
        s64 num = io64(0x290), den = io64(0x298);
        if (mode == 0) { num = (s32)num; den = (s32)den; }
        else if (mode == 1 || mode == 3) den = (s32)den;
        if (den == 0) {
            io9[0x281] |= 0x40;
            setio64(0x2A0, num < 0 ? 1 : -1);
            setio64(0x2A8, num);
        } else {
            io9[0x281] &= ~0x40;
            if (num == INT64_MIN && den == -1) { setio64(0x2A0, num); setio64(0x2A8, 0); }
            else { setio64(0x2A0, num / den); setio64(0x2A8, num % den); }
        }
    } else {
        u64 p = (u64)io64(0x2B8);
        if (!(io9[0x2B0] & 1)) p &= 0xFFFFFFFF;
        u64 res = 0, bit = 1ULL << 62;
        while (bit > p) bit >>= 2;
        while (bit) {
            if (p >= res + bit) { p -= res + bit; res = (res >> 1) + bit; }
            else res >>= 1;
            bit >>= 2;
        }
        u32 r32 = (u32)res;
        memcpy(&io9[0x2B4], &r32, 4);
    }
}

// ---------------- the read/write functions everyone uses ----------------
u8 rd8(u32 a)
{
    u8* p = memPtr(a);
    if (p) return *p;
    if ((a >> 24) == 4) { u16 v = ioRead16(a & ~1); return (a & 1) ? v >> 8 : v & 0xFF; }
    if ((a >> 24) == 8 || (a >> 24) == 9) return 0xFF;
    return 0;
}

u16 rd16(u32 a)
{
    a &= ~1;
    u8* p = memPtr(a);
    if (p) { u16 v; memcpy(&v, p, 2); return v; }
    if ((a >> 24) == 4) return ioRead16(a);
    if ((a >> 24) == 8 || (a >> 24) == 9) return 0xFFFF;
    return 0;
}

u32 rd32(u32 a)
{
    a &= ~3;
    u8* p = memPtr(a);
    if (p) return get32(p);
    if ((a >> 24) == 4) return ioRead32(a);
    if ((a >> 24) == 8 || (a >> 24) == 9) return 0xFFFFFFFF;
    return 0;
}

static bool isBios(u32 a) { return c->num == 9 ? a >= 0xFFFF0000 : a < 0x4000; }

void wr8(u32 a, u8 v)
{
    if (isBios(a)) return;
    u8* p = memPtr(a);
    if (p) { *p = v; return; }
    if ((a >> 24) == 4) ioWrite8(a, v);
}

void wr16(u32 a, u16 v)
{
    a &= ~1;
    if (isBios(a)) return;
    u8* p = memPtr(a);
    if (p) { memcpy(p, &v, 2); return; }
    if ((a >> 24) == 4) ioWrite16(a, v);
}

void wr32(u32 a, u32 v)
{
    a &= ~3;
    if (isBios(a)) return;
    u8* p = memPtr(a);
    if (p) { memcpy(p, &v, 4); return; }
    if ((a >> 24) == 4) ioWrite32(a, v);
}
