// 3d engine
// geometry part is fixed point like the real thing, rasterizer uses floats because its way easier
// no fog, no edge marking, no antialiasing, no shadows
#include "nds.h"
#include <math.h>

u16 color3d[256 * 192];
u8 alpha3d[256 * 192];
static u16 backColor[256 * 192];
static u8 backAlpha[256 * 192];
static bool swapped;

typedef s32 Mtx[16];
static Mtx proj, pos, vec, tex, projSt, texSt, posSt[32], vecSt[32], clipM;
static int mtxMode, posSp, projSp;
static bool clipDirty = true;

struct Vtx { float x, y, z, w, r, g, b, s, t; };
struct Poly { int n; Vtx v[10]; u32 attr, texParam, palBase; };
static Poly polys[2048];
static int npoly, nvert;

static int vx, vy, vz;                 // last vertex (4.12)
static int curR = 31, curG = 31, curB = 31;
static int curS, curT, rawS, rawT;     // 12.4
static u32 pendingAttr, attr, texParam, palBase;
static int prim;
static Vtx strip[4];
static int stripN, stripCount;
static int vpX1, vpY1, vpX2 = 255, vpY2 = 191;
static u16 diffuse, ambient, specular, emission;
static s32 lightVec[4][3];
static u16 lightCol[4];
static u32 swapFlags;
static s32 posResult[4];
static s16 vecResult[3];
static int gxIrqMode;

static void identity(s32* m) { memset(m, 0, 64); m[0] = m[5] = m[10] = m[15] = 0x1000; }

static void mult(s32* m, const s32* n)  // m = n * m
{
    Mtx t;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            s64 s = 0;
            for (int k = 0; k < 4; k++) s += (s64)n[i * 4 + k] * m[k * 4 + j];
            t[i * 4 + j] = (s32)(s >> 12);
        }
    memcpy(m, t, 64);
}

static void updateClip()
{
    if (!clipDirty) return;
    memcpy(clipM, proj, 64);
    mult(clipM, pos);
    clipDirty = false;
}

// applies a matrix to whatever MTX_MODE says
static void applyMtx(const s32* n, bool load, bool isScale)
{
    s32* targets[2] = { NULL, NULL };
    if (mtxMode == 0) targets[0] = proj;
    else if (mtxMode == 1) targets[0] = pos;
    else if (mtxMode == 2) { targets[0] = pos; if (!isScale) targets[1] = vec; }
    else targets[0] = tex;
    for (int i = 0; i < 2; i++) {
        if (!targets[i]) continue;
        if (load) memcpy(targets[i], n, 64);
        else mult(targets[i], n);
    }
    clipDirty = true;
}

// ---------------- polygons ----------------
static int clipPlane(Vtx* in, int n, Vtx* out, int axis, float sign)
{
    int m = 0;
    for (int i = 0; i < n; i++) {
        Vtx& a = in[i];
        Vtx& b = in[(i + 1) % n];
        float da = a.w - sign * (&a.x)[axis];
        float db = b.w - sign * (&b.x)[axis];
        if (da >= 0) out[m++] = a;
        if ((da >= 0) != (db >= 0)) {
            float t = da / (da - db);
            Vtx v;
            float* pv = &v.x; float* pa = &a.x; float* pb = &b.x;
            for (int k = 0; k < 9; k++) pv[k] = pa[k] + (pb[k] - pa[k]) * t;
            out[m++] = v;
        }
    }
    return m;
}

static void addPoly(Vtx* v, int n)
{
    if (npoly >= 2048) return;
    Vtx a[10], b[10];
    memcpy(a, v, n * sizeof(Vtx));
    for (int axis = 0; axis < 3 && n >= 3; axis++) {
        n = clipPlane(a, n, b, axis, 1);
        n = clipPlane(b, n, a, axis, -1);
    }
    if (n < 3) return;
    Poly& p = polys[npoly];
    float vw = vpX2 - vpX1 + 1, vh = vpY2 - vpY1 + 1;
    for (int i = 0; i < n; i++) {
        Vtx q = a[i];
        if (q.w <= 0) q.w = 0.0001f;
        float sx = (q.x / q.w + 1) * vw / 2 + vpX1;
        float sy = 191 - ((q.y / q.w + 1) * vh / 2 + vpY1);
        q.z = (q.z / q.w + 1) / 2;
        q.x = sx; q.y = sy;
        p.v[i] = q;
    }
    // culling
    float area = 0;
    for (int i = 0; i < n; i++) {
        Vtx& c1 = p.v[i];
        Vtx& c2 = p.v[(i + 1) % n];
        area += c1.x * c2.y - c2.x * c1.y;
    }
    bool front = area < 0;
    if (front && !(attr & 0x80)) return;
    if (!front && !(attr & 0x40)) return;
    p.n = n;
    p.attr = attr;
    p.texParam = texParam;
    p.palBase = palBase;
    npoly++;
    nvert += n;
}

static void addVertex()
{
    updateClip();
    s64 x = vx, y = vy, z = vz;
    Vtx v;
    float* out = &v.x;
    for (int i = 0; i < 4; i++)
        out[i] = (float)((x * clipM[i] + y * clipM[4 + i] + z * clipM[8 + i] + ((s64)clipM[12 + i] << 12)) >> 12) / 4096.0f;
    if (((texParam >> 30) & 3) == 3) {  // texcoords from vertex position
        curS = rawS + (s32)((x * tex[0] + y * tex[4] + z * tex[8]) >> 24);
        curT = rawT + (s32)((x * tex[1] + y * tex[5] + z * tex[9]) >> 24);
    }
    v.r = curR; v.g = curG; v.b = curB;
    v.s = curS / 16.0f; v.t = curT / 16.0f;
    strip[stripN++] = v;
    stripCount++;
    if (prim == 0 && stripN == 3) { addPoly(strip, 3); stripN = 0; }
    else if (prim == 1 && stripN == 4) { addPoly(strip, 4); stripN = 0; }
    else if (prim == 2 && stripN == 3) {
        if (stripCount & 1) addPoly(strip, 3);
        else { Vtx t[3] = { strip[1], strip[0], strip[2] }; addPoly(t, 3); }
        strip[0] = strip[1]; strip[1] = strip[2]; stripN = 2;
    } else if (prim == 3 && stripN == 4) {
        Vtx t[4] = { strip[0], strip[1], strip[3], strip[2] };
        addPoly(t, 4);
        strip[0] = strip[2]; strip[1] = strip[3]; stripN = 2;
    }
}

static int sext10(u32 v) { return (s32)(v << 22) >> 22; }

static void doNormal(u32 p)
{
    s32 n[3] = { sext10(p) << 3, sext10(p >> 10) << 3, sext10(p >> 20) << 3 };
    if (((texParam >> 30) & 3) == 2) {  // texcoords from normal
        curS = rawS + (s32)(((s64)n[0] * tex[0] + (s64)n[1] * tex[4] + (s64)n[2] * tex[8]) >> 21);
        curT = rawT + (s32)(((s64)n[0] * tex[1] + (s64)n[1] * tex[5] + (s64)n[2] * tex[9]) >> 21);
    }
    s32 tn[3];
    for (int i = 0; i < 3; i++) tn[i] = (s32)(((s64)n[0] * vec[i] + (s64)n[1] * vec[4 + i] + (s64)n[2] * vec[8 + i]) >> 12);
    int col[3] = { emission & 31, (emission >> 5) & 31, (emission >> 10) & 31 };
    for (int l = 0; l < 4; l++) {
        if (!(attr & (1 << l))) continue;
        s32* L = lightVec[l];
        s32 dif = -(s32)(((s64)L[0] * tn[0] + (s64)L[1] * tn[1] + (s64)L[2] * tn[2]) >> 12);
        if (dif < 0) dif = 0;
        if (dif > 0x1000) dif = 0x1000;
        // specular, roughly: half way between light and eye
        s32 h[3] = { L[0] / 2, L[1] / 2, (L[2] - 0x1000) / 2 };
        s32 spec = -(s32)(((s64)h[0] * tn[0] + (s64)h[1] * tn[1] + (s64)h[2] * tn[2]) >> 12);
        if (spec < 0) spec = 0;
        if (spec > 0x1000) spec = 0x1000;
        spec = (spec * spec) >> 12;
        for (int k = 0; k < 3; k++) {
            int lc = (lightCol[l] >> (k * 5)) & 31;
            int d = (diffuse >> (k * 5)) & 31, a = (ambient >> (k * 5)) & 31, s = (specular >> (k * 5)) & 31;
            col[k] += (d * lc * dif >> 12) / 31 + (s * lc * spec >> 12) / 31 + a * lc / 31;
        }
    }
    curR = col[0] > 31 ? 31 : col[0];
    curG = col[1] > 31 ? 31 : col[1];
    curB = col[2] > 31 ? 31 : col[2];
}

static void render();
void gxIrqCheck();

static void runCmd(u8 op, u32* p)
{
    Mtx m;
    switch (op) {
    case 0x10: mtxMode = p[0] & 3; break;
    case 0x11:  // push
        if (mtxMode == 0) { memcpy(projSt, proj, 64); projSp = 1; }
        else if (mtxMode == 3) memcpy(texSt, tex, 64);
        else { memcpy(posSt[posSp & 31], pos, 64); memcpy(vecSt[posSp & 31], vec, 64); posSp++; }
        break;
    case 0x12: {  // pop
        int n = (s32)(p[0] << 26) >> 26;
        if (mtxMode == 0) { memcpy(proj, projSt, 64); projSp = 0; }
        else if (mtxMode == 3) memcpy(tex, texSt, 64);
        else { posSp -= n; memcpy(pos, posSt[posSp & 31], 64); memcpy(vec, vecSt[posSp & 31], 64); }
        clipDirty = true;
        break;
    }
    case 0x13:  // store
        if (mtxMode == 0) memcpy(projSt, proj, 64);
        else if (mtxMode == 3) memcpy(texSt, tex, 64);
        else { memcpy(posSt[p[0] & 31], pos, 64); memcpy(vecSt[p[0] & 31], vec, 64); }
        break;
    case 0x14:  // restore
        if (mtxMode == 0) memcpy(proj, projSt, 64);
        else if (mtxMode == 3) memcpy(tex, texSt, 64);
        else { memcpy(pos, posSt[p[0] & 31], 64); memcpy(vec, vecSt[p[0] & 31], 64); }
        clipDirty = true;
        break;
    case 0x15: identity(m); applyMtx(m, true, false); break;
    case 0x16: for (int i = 0; i < 16; i++) m[i] = p[i]; applyMtx(m, true, false); break;
    case 0x17: case 0x19:  // 4x3
        for (int i = 0; i < 4; i++) { for (int j = 0; j < 3; j++) m[i * 4 + j] = p[i * 3 + j]; m[i * 4 + 3] = 0; }
        m[15] = 0x1000;
        applyMtx(m, op == 0x17, false);
        break;
    case 0x18: for (int i = 0; i < 16; i++) m[i] = p[i]; applyMtx(m, false, false); break;
    case 0x1A:  // 3x3
        identity(m);
        for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) m[i * 4 + j] = p[i * 3 + j];
        applyMtx(m, false, false);
        break;
    case 0x1B: identity(m); m[0] = p[0]; m[5] = p[1]; m[10] = p[2]; applyMtx(m, false, true); break;
    case 0x1C: identity(m); m[12] = p[0]; m[13] = p[1]; m[14] = p[2]; applyMtx(m, false, false); break;
    case 0x20: curR = p[0] & 31; curG = (p[0] >> 5) & 31; curB = (p[0] >> 10) & 31; break;
    case 0x21: doNormal(p[0]); break;
    case 0x22:
        rawS = (s16)p[0]; rawT = (s16)(p[0] >> 16);
        if (((texParam >> 30) & 3) == 1) {
            curS = (s32)(((s64)rawS * tex[0] + (s64)rawT * tex[4] + tex[8] + tex[12]) >> 12);
            curT = (s32)(((s64)rawS * tex[1] + (s64)rawT * tex[5] + tex[9] + tex[13]) >> 12);
        } else { curS = rawS; curT = rawT; }
        break;
    case 0x23: vx = (s16)p[0]; vy = (s16)(p[0] >> 16); vz = (s16)p[1]; addVertex(); break;
    case 0x24: vx = (s16)((p[0] & 0x3FF) << 6); vy = (s16)(((p[0] >> 10) & 0x3FF) << 6); vz = (s16)(((p[0] >> 20) & 0x3FF) << 6); addVertex(); break;
    case 0x25: vx = (s16)p[0]; vy = (s16)(p[0] >> 16); addVertex(); break;
    case 0x26: vx = (s16)p[0]; vz = (s16)(p[0] >> 16); addVertex(); break;
    case 0x27: vy = (s16)p[0]; vz = (s16)(p[0] >> 16); addVertex(); break;
    case 0x28: vx += sext10(p[0]); vy += sext10(p[0] >> 10); vz += sext10(p[0] >> 20); addVertex(); break;
    case 0x29: pendingAttr = p[0]; break;
    case 0x2A: texParam = p[0]; break;
    case 0x2B: palBase = p[0] & 0x1FFF; break;
    case 0x30:
        diffuse = p[0] & 0x7FFF; ambient = (p[0] >> 16) & 0x7FFF;
        if (p[0] & 0x8000) { curR = diffuse & 31; curG = (diffuse >> 5) & 31; curB = (diffuse >> 10) & 31; }
        break;
    case 0x31: specular = p[0] & 0x7FFF; emission = (p[0] >> 16) & 0x7FFF; break;
    case 0x32: {
        int l = p[0] >> 30;
        s32 n[3] = { sext10(p[0]) << 3, sext10(p[0] >> 10) << 3, sext10(p[0] >> 20) << 3 };
        for (int i = 0; i < 3; i++) lightVec[l][i] = (s32)(((s64)n[0] * vec[i] + (s64)n[1] * vec[4 + i] + (s64)n[2] * vec[8 + i]) >> 12);
        break;
    }
    case 0x33: lightCol[p[0] >> 30] = p[0] & 0x7FFF; break;
    case 0x40: prim = p[0] & 3; stripN = 0; stripCount = 0; attr = pendingAttr; break;
    case 0x50: swapFlags = p[0]; render(); npoly = 0; nvert = 0; break;
    case 0x60: vpX1 = p[0] & 0xFF; vpY1 = (p[0] >> 8) & 0xFF; vpX2 = (p[0] >> 16) & 0xFF; vpY2 = p[0] >> 24; break;
    case 0x71: {
        updateClip();
        vx = (s16)p[0]; vy = (s16)(p[0] >> 16); vz = (s16)p[1];
        for (int i = 0; i < 4; i++)
            posResult[i] = (s32)(((s64)vx * clipM[i] + (s64)vy * clipM[4 + i] + (s64)vz * clipM[8 + i] + ((s64)clipM[12 + i] << 12)) >> 12);
        break;
    }
    case 0x72: {
        s32 n[3] = { sext10(p[0]) << 3, sext10(p[0] >> 10) << 3, sext10(p[0] >> 20) << 3 };
        for (int i = 0; i < 3; i++) vecResult[i] = (s16)(((s64)n[0] * vec[i] + (s64)n[1] * vec[4 + i] + (s64)n[2] * vec[8 + i]) >> 12);
        break;
    }
    // 0x70 box test: always says visible (see gxRead), 0x34 shininess: ignored
    }
}

static int paramCount(u8 op)
{
    switch (op) {
    case 0x10: case 0x12: case 0x13: case 0x14: case 0x20: case 0x21: case 0x22: case 0x24: case 0x25:
    case 0x26: case 0x27: case 0x28: case 0x29: case 0x2A: case 0x2B: case 0x30: case 0x31: case 0x32:
    case 0x33: case 0x40: case 0x50: case 0x60: case 0x72: return 1;
    case 0x23: case 0x71: return 2;
    case 0x1B: case 0x1C: case 0x70: return 3;
    case 0x1A: return 9;
    case 0x17: case 0x19: return 12;
    case 0x16: case 0x18: return 16;
    case 0x34: return 32;
    }
    return 0;
}

// packed commands through 0x4000400
static u32 packed, params[32];
static int packPos = 4, nparams;
static u8 dOp; static int dN; static u32 dParams[32];

static void advancePacked()
{
    while (packPos < 4) {
        u8 op = (packed >> (packPos * 8)) & 0xFF;
        if (paramCount(op) > 0) return;
        runCmd(op, params);
        packPos++;
    }
}

void gxWrite(u32 a, u32 v)
{
    u32 o = a & 0xFFF;
    if (o < 0x440) {
        if (packPos >= 4) { packed = v; packPos = 0; nparams = 0; advancePacked(); }
        else {
            u8 op = (packed >> (packPos * 8)) & 0xFF;
            params[nparams++] = v;
            if (nparams >= paramCount(op)) { runCmd(op, params); nparams = 0; packPos++; advancePacked(); }
        }
    } else if (o < 0x600) {
        u8 op = (o - 0x400) >> 2;
        if (op != dOp) { dOp = op; dN = 0; }
        dParams[dN++] = v;
        if (dN >= paramCount(op)) { runCmd(op, dParams); dN = 0; }
    } else if (o == 0x600) {
        gxIrqMode = v >> 30;
        gxIrqCheck();
    }
}

u32 gxRead(u32 a)
{
    u32 o = a & 0xFFF;
    if (o == 0x600) return (1u << 26) | (1u << 25) | 2 | ((posSp & 31) << 8) | (projSp << 13) | ((u32)gxIrqMode << 30);
    if (o == 0x604) return npoly | (nvert << 16);
    if (o >= 0x620 && o < 0x630) return posResult[(o - 0x620) / 4];
    if (o >= 0x630 && o < 0x638) { int i = (o - 0x630) / 2; return (u16)vecResult[i] | (i < 2 ? ((u32)(u16)vecResult[i + 1] << 16) : 0); }
    if (o >= 0x640 && o < 0x680) { updateClip(); return clipM[(o - 0x640) / 4]; }
    if (o >= 0x680 && o < 0x6A4) { int i = (o - 0x680) / 4; return vec[(i / 3) * 4 + i % 3]; }
    return 0;
}

void gxVblank()
{
    if (swapped) {
        memcpy(color3d, backColor, sizeof color3d);
        memcpy(alpha3d, backAlpha, sizeof alpha3d);
        swapped = false;
    }
    gxIrqCheck();
}

// our fifo is always empty, so "less than half full" and "empty" are always true
void gxIrqCheck()
{
    if (gxIrqMode == 1 || gxIrqMode == 2) irq(&cpu9, 21);
}

// ---------------- rasterizer ----------------
static float zbuf[256 * 192];

static u8 tex8(u32 off) { u8* p = texSlot[(off >> 14) & 31]; return p ? p[off & 0x3FFF] : 0; }
static u16 tex16(u32 off) { return tex8(off) | (tex8(off + 1) << 8); }
static u16 texPal16(u32 off) { u8* p = texPal[(off >> 14) % 6]; return p ? (p[off & 0x3FFF] | (p[(off & 0x3FFF) + 1] << 8)) : 0; }

// returns color with alpha in bits 16-20
static u32 texel(Poly& p, float fs, float ft)
{
    u32 tp = p.texParam;
    int fmt = (tp >> 26) & 7;
    int w = 8 << ((tp >> 20) & 7), h = 8 << ((tp >> 23) & 7);
    int s = (int)floorf(fs), t = (int)floorf(ft);
    if (tp & 0x10000) {
        if ((tp & 0x40000) && ((s / w) & 1) != (s < 0)) s = w - 1 - (s & (w - 1));
        else s &= w - 1;
    } else s = s < 0 ? 0 : s >= w ? w - 1 : s;
    if (tp & 0x20000) {
        if ((tp & 0x80000) && ((t / h) & 1) != (t < 0)) t = h - 1 - (t & (h - 1));
        else t &= h - 1;
    } else t = t < 0 ? 0 : t >= h ? h - 1 : t;
    u32 addr = (tp & 0xFFFF) * 8;
    u32 pb = p.palBase * 16;
    bool c0 = tp & (1 << 29);
    switch (fmt) {
    case 1: { u8 b = tex8(addr + t * w + s); int a = b >> 5; return texPal16(pb + (b & 31) * 2) | ((a * 4 + a / 2) << 16); }
    case 2: {
        int i = (tex8(addr + (t * w + s) / 4) >> ((s & 3) * 2)) & 3;
        return texPal16(p.palBase * 8 + i * 2) | ((c0 && !i) ? 0 : 31 << 16);
    }
    case 3: {
        int i = (tex8(addr + (t * w + s) / 2) >> ((s & 1) * 4)) & 15;
        return texPal16(pb + i * 2) | ((c0 && !i) ? 0 : 31 << 16);
    }
    case 4: { int i = tex8(addr + t * w + s); return texPal16(pb + i * 2) | ((c0 && !i) ? 0 : 31 << 16); }
    case 5: {  // 4x4 compressed
        int blk = (t / 4) * (w / 4) + s / 4;
        u8 bits = tex8(addr + blk * 4 + (t & 3));
        int i = (bits >> ((s & 3) * 2)) & 3;
        u32 iaddr = 0x20000 + ((addr & 0x1FFFF) >> 1) + ((addr >> 17) == 2 ? 0x10000 : 0) + blk * 2;
        u16 info = tex16(iaddr);
        u32 po = pb + (info & 0x3FFF) * 4;
        int mode = info >> 14;
        if (i < 2 || (i == 2 && mode != 1 && mode != 3) || (i == 3 && mode == 2))
            return texPal16(po + i * 2) | (31 << 16);
        if (i == 3 && (mode == 0 || mode == 1)) return 0;
        u16 a = texPal16(po), b = texPal16(po + 2);
        int wa, wb;
        if (mode == 1) { wa = 4; wb = 4; }
        else if (i == 2) { wa = 5; wb = 3; }
        else { wa = 3; wb = 5; }
        u16 out = 0;
        for (int k = 0; k < 15; k += 5) out |= ((((a >> k) & 31) * wa + ((b >> k) & 31) * wb) / 8) << k;
        return out | (31 << 16);
    }
    case 6: { u8 b = tex8(addr + t * w + s); return texPal16(pb + (b & 7) * 2) | ((b >> 3) << 16); }
    case 7: { u16 v = tex16(addr + (t * w + s) * 2); return (v & 0x7FFF) | ((v & 0x8000) ? 31 << 16 : 0); }
    }
    return 0x7FFF | (31 << 16);
}

static void drawTri(Poly& p, Vtx& a, Vtx& b, Vtx& cc, bool wbuf)
{
    float area = (b.x - a.x) * (cc.y - a.y) - (b.y - a.y) * (cc.x - a.x);
    if (fabsf(area) < 0.0001f) return;
    int minx = (int)floorf(fminf(a.x, fminf(b.x, cc.x))), maxx = (int)ceilf(fmaxf(a.x, fmaxf(b.x, cc.x)));
    int miny = (int)floorf(fminf(a.y, fminf(b.y, cc.y))), maxy = (int)ceilf(fmaxf(a.y, fmaxf(b.y, cc.y)));
    if (minx < 0) minx = 0;
    if (miny < 0) miny = 0;
    if (maxx > 255) maxx = 255;
    if (maxy > 191) maxy = 191;
    u32 disp = io9[0x60] | (io9[0x61] << 8);
    int fmt = (p.texParam >> 26) & 7;
    bool useTex = fmt && (disp & 1);
    int polyA = (p.attr >> 16) & 31;
    int mode = (p.attr >> 4) & 3;
    int alphaRef = (disp & 4) ? (io9[0x340] & 31) : 0;
    bool blendOn = disp & 8;
    float iwa = 1 / a.w, iwb = 1 / b.w, iwc = 1 / cc.w;
    for (int y = miny; y <= maxy; y++) {
        for (int x = minx; x <= maxx; x++) {
            float px = x + 0.5f, py = y + 0.5f;
            float w0 = ((b.x - px) * (cc.y - py) - (b.y - py) * (cc.x - px)) / area;
            float w1 = ((cc.x - px) * (a.y - py) - (cc.y - py) * (a.x - px)) / area;
            float w2 = 1 - w0 - w1;
            if (w0 < 0 || w1 < 0 || w2 < 0) continue;
            float iw = w0 * iwa + w1 * iwb + w2 * iwc;
            float pw = 1 / iw;
            float depth = wbuf ? pw : w0 * a.z + w1 * b.z + w2 * cc.z;
            int i = y * 256 + x;
            bool pass = (p.attr & 0x4000) ? depth <= zbuf[i] + 0.0001f : depth < zbuf[i];
            if (!pass) continue;
            // perspective correct interpolation
            float k0 = w0 * iwa * pw, k1 = w1 * iwb * pw, k2 = w2 * iwc * pw;
            int vr = (int)(k0 * a.r + k1 * b.r + k2 * cc.r);
            int vg = (int)(k0 * a.g + k1 * b.g + k2 * cc.g);
            int vb = (int)(k0 * a.b + k1 * b.b + k2 * cc.b);
            if (mode == 2 && !(disp & 2)) {  // toon table
                u16 tc = io9[0x380 + (vr & 31) * 2] | (io9[0x381 + (vr & 31) * 2] << 8);
                vr = tc & 31; vg = (tc >> 5) & 31; vb = (tc >> 10) & 31;
            }
            int r = vr, g = vg, bl = vb, al = polyA;
            if (useTex) {
                u32 tx = texel(p, k0 * a.s + k1 * b.s + k2 * cc.s, k0 * a.t + k1 * b.t + k2 * cc.t);
                int tr = tx & 31, tg = (tx >> 5) & 31, tb = (tx >> 10) & 31, ta = (tx >> 16) & 31;
                if (mode == 1) {  // decal
                    r = (tr * ta + vr * (31 - ta)) / 31;
                    g = (tg * ta + vg * (31 - ta)) / 31;
                    bl = (tb * ta + vb * (31 - ta)) / 31;
                } else {
                    r = ((tr + 1) * (vr + 1) - 1) / 32;
                    g = ((tg + 1) * (vg + 1) - 1) / 32;
                    bl = ((tb + 1) * (vb + 1) - 1) / 32;
                    al = ((ta + 1) * (polyA + 1) - 1) / 32;
                }
            }
            if (al == 0 || al <= alphaRef) continue;
            u16 col = (r & 31) | ((g & 31) << 5) | ((bl & 31) << 10);
            if (al < 31 && blendOn && backAlpha[i]) {
                u16 d = backColor[i];
                int a1 = al + 1, a2 = 31 - al;
                col = ((r * a1 + (d & 31) * a2) / 32) | ((((g * a1 + ((d >> 5) & 31) * a2) / 32)) << 5) | ((((bl * a1 + ((d >> 10) & 31) * a2) / 32)) << 10);
                if (backAlpha[i] > al) al = backAlpha[i];
            }
            backColor[i] = col | 0x8000;
            backAlpha[i] = al;
            if (al == 31 || (p.attr & 0x800)) zbuf[i] = depth;
        }
    }
}

static void render()
{
    u32 cc = io9[0x350] | (io9[0x351] << 8) | (io9[0x352] << 16) | (io9[0x353] << 24);
    u16 cd = (io9[0x354] | (io9[0x355] << 8)) & 0x7FFF;
    bool wbuf = swapFlags & 2;
    float clearZ = wbuf ? 1e30f : (cd * 0x200 + 0x1FF) / (float)0xFFFFFF;
    int ca = (cc >> 16) & 31;
    for (int i = 0; i < 256 * 192; i++) {
        backColor[i] = (cc & 0x7FFF) | (ca ? 0x8000 : 0);
        backAlpha[i] = ca;
        zbuf[i] = clearZ;
    }
    for (int pass = 0; pass < 2; pass++) {  // opaque first then translucent
        for (int i = 0; i < npoly; i++) {
            Poly& p = polys[i];
            int fmt = (p.texParam >> 26) & 7;
            bool trans = ((p.attr >> 16) & 31) < 31 || fmt == 1 || fmt == 6;
            if (trans != (pass == 1)) continue;
            if (((p.attr >> 4) & 3) == 3) continue;  // shadow polys, skip
            if (((p.attr >> 16) & 31) == 0) continue;  // wireframe, skip
            for (int k = 1; k + 1 < p.n; k++) drawTri(p, p.v[0], p.v[k], p.v[k + 1], wbuf);
        }
    }
    swapped = true;
}
