// 2d graphics: both engines, backgrounds + sprites + windows + blending
// draws one line at a time into screen[]
#include "nds.h"

u32 screen[256 * 384];
static s32 refX[2][2], refY[2][2];
static bool refDirty[2][2];

void affineWritten(int eng, int bg) { refDirty[eng & 1][bg & 1] = true; }
void latchAffine() { refDirty[0][0] = refDirty[0][1] = refDirty[1][0] = refDirty[1][1] = true; }

struct Eng {
    int n;       // 0 = A, 1 = B
    u8* io;
    u8** bg; int bgPages;
    u8** obj; int objPages;
    u8* pal;     // bg palette, obj palette is +0x200
    u8* oam;
    u8** bgExt;
    u8* objExt;
};

static u16 R16(u8* io, int o) { return io[o] | (io[o + 1] << 8); }
static u32 R32(u8* io, int o) { return R16(io, o) | ((u32)R16(io, o + 2) << 16); }

static u8 vr8(u8** t, int np, u32 off)
{
    u8* p = t[(off >> 14) % np];
    return p ? p[off & 0x3FFF] : 0;
}
static u16 vr16(u8** t, int np, u32 off)
{
    u8* p = t[(off >> 14) % np];
    return p ? p[off & 0x3FFE] | (p[(off & 0x3FFE) + 1] << 8) : 0;
}
static u16 palCol(u8* p, int i) { return (p[i * 2] | (p[i * 2 + 1] << 8)) & 0x7FFF; }

// ---------- backgrounds ----------
static void textBG(Eng& e, int bg, int y, u16* out)
{
    u16 cnt = R16(e.io, 8 + bg * 2);
    u32 dispcnt = R32(e.io, 0);
    int hofs = R16(e.io, 0x10 + bg * 4) & 511, vofs = R16(e.io, 0x12 + bg * 4) & 511;
    u32 charBase = ((cnt >> 2) & 15) * 0x4000, scrBase = ((cnt >> 8) & 31) * 0x800;
    if (e.n == 0) { charBase += ((dispcnt >> 24) & 7) * 0x10000; scrBase += ((dispcnt >> 27) & 7) * 0x10000; }
    bool c256 = cnt & 0x80;
    int w = (cnt & 0x4000) ? 512 : 256, h = (cnt & 0x8000) ? 512 : 256;
    int yy = (y + vofs) & (h - 1);
    bool ext = c256 && (dispcnt & 0x40000000);
    int slot = bg;
    if (bg < 2 && (cnt & 0x2000)) slot += 2;
    for (int x = 0; x < 256; x++) {
        int xx = (x + hofs) & (w - 1);
        u32 sb = scrBase + ((yy & 255) >> 3) * 64 + ((xx & 255) >> 3) * 2;
        if (xx >= 256) sb += 0x800;
        if (yy >= 256) sb += (w == 512) ? 0x1000 : 0x800;
        u16 te = vr16(e.bg, e.bgPages, sb);
        int tx = xx & 7, ty = yy & 7;
        if (te & 0x400) tx = 7 - tx;
        if (te & 0x800) ty = 7 - ty;
        int tile = te & 0x3FF;
        out[x] = 0;
        if (c256) {
            u8 ci = vr8(e.bg, e.bgPages, charBase + tile * 64 + ty * 8 + tx);
            if (!ci) continue;
            if (ext) { u8* ep = e.bgExt[slot]; out[x] = ep ? palCol(ep, (te >> 12) * 256 + ci) | 0x8000 : 0; }
            else out[x] = palCol(e.pal, ci) | 0x8000;
        } else {
            u8 b = vr8(e.bg, e.bgPages, charBase + tile * 32 + ty * 4 + tx / 2);
            u8 ci = (tx & 1) ? b >> 4 : b & 15;
            if (!ci) continue;
            out[x] = palCol(e.pal, (te >> 12) * 16 + ci) | 0x8000;
        }
    }
}

// type: 0 = affine, 1 = ext affine with 16bit map, 2 = 256 color bitmap, 3 = direct color bitmap, 4 = big bitmap
static void affineBG(Eng& e, int bg, u16* out, int type)
{
    u16 cnt = R16(e.io, 8 + bg * 2);
    u32 dispcnt = R32(e.io, 0);
    int o = 0x20 + (bg - 2) * 0x10;
    s32 pa = (s16)R16(e.io, o), pc = (s16)R16(e.io, o + 4);
    s32 x = refX[e.n][bg - 2], y = refY[e.n][bg - 2];
    int sz = cnt >> 14;
    int w, h;
    if (type <= 1) w = h = 128 << sz;
    else if (type == 4) { w = sz == 0 ? 512 : 1024; h = sz == 0 ? 1024 : 512; }
    else { static const int bw[4] = { 128, 256, 512, 512 }, bh[4] = { 128, 256, 256, 512 }; w = bw[sz]; h = bh[sz]; }
    bool wrap = cnt & 0x2000;
    u32 charBase = ((cnt >> 2) & 15) * 0x4000, scrBase = ((cnt >> 8) & 31) * 0x800;
    if (e.n == 0) { charBase += ((dispcnt >> 24) & 7) * 0x10000; scrBase += ((dispcnt >> 27) & 7) * 0x10000; }
    u32 bmpBase = ((cnt >> 8) & 31) * 0x4000;
    if (type == 4) bmpBase = 0;
    bool ext = dispcnt & 0x40000000;
    for (int i = 0; i < 256; i++, x += pa, y += pc) {
        int tx = x >> 8, ty = y >> 8;
        out[i] = 0;
        if (wrap) { tx &= w - 1; ty &= h - 1; }
        else if (tx < 0 || ty < 0 || tx >= w || ty >= h) continue;
        if (type == 0) {
            u8 tile = vr8(e.bg, e.bgPages, scrBase + (ty >> 3) * (w >> 3) + (tx >> 3));
            u8 ci = vr8(e.bg, e.bgPages, charBase + tile * 64 + (ty & 7) * 8 + (tx & 7));
            if (ci) out[i] = palCol(e.pal, ci) | 0x8000;
        } else if (type == 1) {
            u16 te = vr16(e.bg, e.bgPages, scrBase + ((ty >> 3) * (w >> 3) + (tx >> 3)) * 2);
            int px = tx & 7, py = ty & 7;
            if (te & 0x400) px = 7 - px;
            if (te & 0x800) py = 7 - py;
            u8 ci = vr8(e.bg, e.bgPages, charBase + (te & 0x3FF) * 64 + py * 8 + px);
            if (!ci) continue;
            if (ext) { u8* ep = e.bgExt[bg]; if (ep) out[i] = palCol(ep, (te >> 12) * 256 + ci) | 0x8000; }
            else out[i] = palCol(e.pal, ci) | 0x8000;
        } else if (type == 2 || type == 4) {
            u8 ci = vr8(e.bg, e.bgPages, bmpBase + ty * w + tx);
            if (ci) out[i] = palCol(e.pal, ci) | 0x8000;
        } else {
            u16 v = vr16(e.bg, e.bgPages, bmpBase + (ty * w + tx) * 2);
            if (v & 0x8000) out[i] = v;
        }
    }
}

// ---------- sprites ----------
static const int objW[3][4] = { { 8, 16, 32, 64 }, { 16, 32, 32, 64 }, { 8, 8, 16, 32 } };
static const int objH[3][4] = { { 8, 16, 32, 64 }, { 8, 8, 16, 32 }, { 16, 32, 32, 64 } };

static u16 objPixel(Eng& e, u16 a0, u16 a2, int w, int tx, int ty)
{
    u32 dispcnt = R32(e.io, 0);
    int tile = a2 & 0x3FF;
    if (((a0 >> 10) & 3) == 3) {  // bitmap sprite
        u32 addr;
        if (dispcnt & 0x40) addr = tile * (128 << ((dispcnt >> 22) & 1)) + (ty * w + tx) * 2;
        else {
            bool wide = dispcnt & 0x20;
            int mask = wide ? 0x1F : 0x0F;
            addr = (tile & mask) * 0x10 + (tile & ~mask) * 0x80 + (ty * (wide ? 256 : 128) + tx) * 2;
        }
        u16 v = vr16(e.obj, e.objPages, addr);
        return (v & 0x8000) ? v : 0;
    }
    bool c256 = a0 & 0x2000;
    u32 addr;
    if (dispcnt & 0x10) {  // 1d mapping
        u32 base = tile * (32 << ((dispcnt >> 20) & 3));
        int tnum = (ty >> 3) * (w >> 3) + (tx >> 3);
        addr = base + tnum * (c256 ? 64 : 32);
    } else {  // 2d mapping, 32 tiles per row
        addr = tile * 32 + (ty >> 3) * 1024 + (tx >> 3) * (c256 ? 64 : 32);
    }
    u8* objPal = e.pal + 0x200;
    if (c256) {
        u8 ci = vr8(e.obj, e.objPages, addr + (ty & 7) * 8 + (tx & 7));
        if (!ci) return 0;
        if (dispcnt & 0x80000000) return e.objExt ? palCol(e.objExt, (a2 >> 12) * 256 + ci) | 0x8000 : 0;
        return palCol(objPal, ci) | 0x8000;
    }
    u8 b = vr8(e.obj, e.objPages, addr + (ty & 7) * 4 + (tx & 7) / 2);
    u8 ci = (tx & 1) ? b >> 4 : b & 15;
    if (!ci) return 0;
    return palCol(objPal, (a2 >> 12) * 16 + ci) | 0x8000;
}

// flags: bit0 = semi transparent, bit1 = inside obj window
static void objLine(Eng& e, int y, u16* col, u8* prio, u8* flags)
{
    for (int i = 0; i < 256; i++) { col[i] = 0; prio[i] = 4; flags[i] = 0; }
    for (int i = 0; i < 128; i++) {
        u8* o = e.oam + i * 8;
        u16 a0 = R16(o, 0), a1 = R16(o, 2), a2 = R16(o, 4);
        bool aff = a0 & 0x100;
        if (!aff && (a0 & 0x200)) continue;  // hidden
        int shape = a0 >> 14, size = a1 >> 14;
        if (shape == 3) continue;
        int w = objW[shape][size], h = objH[shape][size];
        bool dbl = aff && (a0 & 0x200);
        int bw = dbl ? w * 2 : w, bh = dbl ? h * 2 : h;
        int sy = a0 & 0xFF;
        if (sy >= 192) sy -= 256;
        int sx = a1 & 0x1FF;
        if (sx >= 256) sx -= 512;
        int ly = y - sy;
        if (ly < 0 || ly >= bh) continue;
        int mode = (a0 >> 10) & 3, pr = (a2 >> 10) & 3;
        s32 pa = 256, pb = 0, pc = 0, pd = 256;
        if (aff) {
            u8* ap = e.oam + ((a1 >> 9) & 31) * 32;
            pa = (s16)R16(ap, 6); pb = (s16)R16(ap, 14); pc = (s16)R16(ap, 22); pd = (s16)R16(ap, 30);
        }
        for (int lx = 0; lx < bw; lx++) {
            int x = sx + lx;
            if (x < 0 || x >= 256) continue;
            int tx, ty;
            if (aff) {
                int cx = lx - bw / 2, cy = ly - bh / 2;
                tx = ((pa * cx + pb * cy) >> 8) + w / 2;
                ty = ((pc * cx + pd * cy) >> 8) + h / 2;
                if (tx < 0 || ty < 0 || tx >= w || ty >= h) continue;
            } else {
                tx = (a1 & 0x1000) ? w - 1 - lx : lx;
                ty = (a1 & 0x2000) ? h - 1 - ly : ly;
            }
            u16 cc = objPixel(e, a0, a2, w, tx, ty);
            if (!(cc & 0x8000)) continue;
            if (mode == 2) { flags[x] |= 2; continue; }
            if ((col[x] & 0x8000) && prio[x] <= pr) continue;
            col[x] = cc;
            prio[x] = pr;
            flags[x] = (flags[x] & 2) | (mode == 1);
        }
    }
}

// ---------- putting it together ----------
static u32 toRGB(u16 c)
{
    u32 r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
    return 0xFF000000 | (((r << 3) | (r >> 2)) << 16) | (((g << 3) | (g >> 2)) << 8) | ((b << 3) | (b >> 2));
}

static u16 blend(u16 a, u16 b, int ea, int eb)
{
    int r = ((a & 31) * ea + (b & 31) * eb) >> 4;
    int g = (((a >> 5) & 31) * ea + ((b >> 5) & 31) * eb) >> 4;
    int bl = (((a >> 10) & 31) * ea + ((b >> 10) & 31) * eb) >> 4;
    if (r > 31) r = 31;
    if (g > 31) g = 31;
    if (bl > 31) bl = 31;
    return r | (g << 5) | (bl << 10);
}

static u16 bright(u16 c, int f, bool up)
{
    int r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
    if (up) { r += (31 - r) * f / 16; g += (31 - g) * f / 16; b += (31 - b) * f / 16; }
    else { r -= r * f / 16; g -= g * f / 16; b -= b * f / 16; }
    return r | (g << 5) | (b << 10);
}

static void engineLine(Eng& e, int y, u32* dst)
{
    u32 dispcnt = R32(e.io, 0);
    int dmode = (dispcnt >> 16) & 3;
    if (e.n == 1) dmode &= 1;
    u16 line[256];
    if (dmode == 0 || (dispcnt & 0x80)) {
        for (int x = 0; x < 256; x++) line[x] = 0x7FFF;
    } else if (dmode == 2) {
        u8* p = vram + ((dispcnt >> 18) & 3) * 0x20000 + y * 512;
        for (int x = 0; x < 256; x++) line[x] = (p[x * 2] | (p[x * 2 + 1] << 8)) & 0x7FFF;
    } else if (dmode == 3) {
        for (int x = 0; x < 256; x++) line[x] = 0;  // main memory display, not done
    } else {
        static u16 bgl[4][256];
        static u16 objc[256];
        static u8 objp[256], objf[256];
        bool on[4];
        int mode = dispcnt & 7;
        bool is3d = e.n == 0 && (dispcnt & 8);
        for (int bg = 0; bg < 4; bg++) {
            on[bg] = dispcnt & (0x100 << bg);
            if (!on[bg]) continue;
            if (bg == 0 && is3d) {
                for (int x = 0; x < 256; x++) bgl[0][x] = color3d[y * 256 + x];
                continue;
            }
            if (bg >= 2 && refDirty[e.n][bg - 2]) {
                int o = 0x28 + (bg - 2) * 0x10;
                refX[e.n][bg - 2] = (s32)(R32(e.io, o) << 4) >> 4;
                refY[e.n][bg - 2] = (s32)(R32(e.io, o + 4) << 4) >> 4;
                refDirty[e.n][bg - 2] = false;
            }
            int type = -1;  // -1 = text
            if (bg == 2 && (mode == 2 || mode == 4)) type = 0;
            if (bg == 3 && (mode == 1 || mode == 2)) type = 0;
            if ((bg == 3 && mode >= 3 && mode <= 5) || (bg == 2 && mode == 5)) {
                u16 cnt = R16(e.io, 8 + bg * 2);
                type = !(cnt & 0x80) ? 1 : (cnt & 4) ? 3 : 2;
            }
            if (mode == 6) { if (bg == 2) type = 4; else if (bg != 0) { on[bg] = false; continue; } }
            if (type < 0) textBG(e, bg, y, bgl[bg]);
            else {
                affineBG(e, bg, bgl[bg], type);
                int o = 0x20 + (bg - 2) * 0x10;
                refX[e.n][bg - 2] += (s16)R16(e.io, o + 2);
                refY[e.n][bg - 2] += (s16)R16(e.io, o + 6);
            }
        }
        static int layerMask = getenv("NDSLAYERS") ? strtol(getenv("NDSLAYERS"), NULL, 16) : 0xFFFF;  // debug: turn layers off (A = bits 0-4, B = bits 8-12)
        bool objOn = (dispcnt & 0x1000) && (layerMask & (0x10 << (e.n * 8)));
        for (int bg = 0; bg < 4; bg++) if (!(layerMask & (1 << (bg + e.n * 8)))) on[bg] = false;
        if (objOn) objLine(e, y, objc, objp, objf);

        u16 bldcnt = R16(e.io, 0x50), bldalpha = R16(e.io, 0x52);
        int eva = bldalpha & 31, evb = (bldalpha >> 8) & 31, evy = R16(e.io, 0x54) & 31;
        if (eva > 16) eva = 16;
        if (evb > 16) evb = 16;
        if (evy > 16) evy = 16;
        int effect = (bldcnt >> 6) & 3;
        bool anyWin = dispcnt & 0xE000;
        u16 backdrop = palCol(e.pal, 0);
        for (int x = 0; x < 256; x++) {
            // which window are we in
            int mask = 0x3F;
            if (anyWin) {
                mask = e.io[0x4A];  // outside
                if ((dispcnt & 0x8000) && objOn && (objf[x] & 2)) mask = e.io[0x4B];
                for (int wn = 1; wn >= 0; wn--) {
                    if (!(dispcnt & (0x2000 << wn))) continue;
                    int x1 = e.io[0x41 + wn * 2], x2 = e.io[0x40 + wn * 2];
                    int y1 = e.io[0x45 + wn * 2], y2 = e.io[0x44 + wn * 2];
                    bool iny = y1 <= y2 ? (y >= y1 && y < y2) : (y >= y1 || y < y2);
                    bool inx = x1 <= x2 ? (x >= x1 && x < x2) : (x >= x1 || x < x2);
                    if (iny && inx) mask = e.io[0x48 + wn];
                }
            }
            // find top 2 layers
            int top = 5, second = 5;
            u16 topc = backdrop, secc = backdrop;
            for (int p = 3; p >= 0; p--) {
                for (int bg = 3; bg >= 0; bg--) {
                    if (!on[bg] || !(mask & (1 << bg)) || (R16(e.io, 8 + bg * 2) & 3) != p) continue;
                    if (!(bgl[bg][x] & 0x8000)) continue;
                    second = top; secc = topc;
                    top = bg; topc = bgl[bg][x];
                }
                if (objOn && (mask & 0x10) && (objc[x] & 0x8000) && objp[x] == p) {
                    second = top; secc = topc;
                    top = 4; topc = objc[x];
                }
            }
            u16 out = topc & 0x7FFF;
            bool t2 = bldcnt & (0x100 << second);
            if (top == 4 && (objf[x] & 1) && t2) out = blend(topc, secc, eva, evb);
            else if (top == 0 && is3d && alpha3d[y * 256 + x] < 31 && t2) {
                int a = alpha3d[y * 256 + x] + 1;
                out = blend(topc, secc, a >> 1, 16 - (a >> 1));
            } else if ((mask & 0x20) && (bldcnt & (1 << top))) {
                if (effect == 1 && t2) out = blend(topc, secc, eva, evb);
                else if (effect == 2) out = bright(out, evy, true);
                else if (effect == 3) out = bright(out, evy, false);
            }
            line[x] = out;
        }
    }
    u16 mb = R16(e.io, 0x6C);
    int f = mb & 31, m = mb >> 14;
    if (f > 16) f = 16;
    for (int x = 0; x < 256; x++) {
        u16 cc = line[x];
        if (m == 1) cc = bright(cc, f, true);
        else if (m == 2) cc = bright(cc, f, false);
        dst[x] = toRGB(cc);
    }
}

void drawLine(int y)
{
    Eng a = { 0, io9, bgA, 32, objA, 16, pal, oam, bgAext, objAext };
    Eng b = { 1, io9 + 0x1000, bgB, 8, objB, 8, pal + 0x400, oam + 0x400, bgBext, objBext };
    bool aTop = io9[0x305] & 0x80;  // POWCNT1 bit 15
    engineLine(a, y, &screen[(aTop ? y : y + 192) * 256]);
    engineLine(b, y, &screen[(aTop ? y + 192 : y) * 256]);
}
