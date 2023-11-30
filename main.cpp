// my nds emulator
// main loop, rom loading, input
//
// controls: arrows, X=A, Z=B, S=X, A=Y, Q=L, W=R, enter=start, rshift=select
//           mouse on the bottom screen = touch, esc = quit
#include <SDL2/SDL.h>
#include "nds.h"

extern u8 bios9[], bios7[];
extern bool inHblank;

static void put32(u8* p, u32 v) { memcpy(p, &v, 4); }

// we dont have the real bios so this is a tiny irq handler that does what the real one does:
// save regs, jump to the games handler, restore, return
static void makeBios()
{
    put32(&bios9[0x18], 0xEA000008);  // b 0x40
    put32(&bios7[0x18], 0xEA000008);
    static const u32 h9[] = { 0xE92D500F, 0xEE190F11, 0xE1A00620, 0xE1A00600, 0xE2800901,  // r0 = dtcm end
                              0xE28FE000, 0xE510F004, 0xE8BD500F, 0xE25EF004 };
    static const u32 h7[] = { 0xE92D500F, 0xE3A00301,  // r0 = 0x04000000 (handler at 0x0380FFFC)
                              0xE28FE000, 0xE510F004, 0xE8BD500F, 0xE25EF004 };
    for (int i = 0; i < 9; i++) put32(&bios9[0x40 + i * 4], h9[i]);
    for (int i = 0; i < 6; i++) put32(&bios7[0x40 + i * 4], h7[i]);
}

// debug profiler: NDSPROF=1 samples where the arm9 is
static u32 profPc[4096], profN[4096];
static bool profOn;

static void runCycles(int cyc)
{
    for (int done = 0; done < cyc; done += 16) {
        c = &cpu9;
        for (int i = 0; i < 16; i++) cpuStep();
        if (profOn) {
            u32 pc = cpu9.halted ? 0xFFFFFFFF : cpu9.r[15];
            u32 hsh = (pc >> 2) * 2654435761u >> 20;
            for (int tries = 0; profN[hsh] && profPc[hsh] != pc && tries < 4096; tries++) hsh = (hsh + 1) & 4095;
            profPc[hsh] = pc; profN[hsh]++;
        }
        c = &cpu7;
        for (int i = 0; i < 8; i++) cpuStep();
        tickTimers(&cpu9, 16);
        tickTimers(&cpu7, 16);
    }
}

static void runFrame()
{
    for (vcount = 0; vcount < 263; vcount++) {
        if (vcount == 0) latchAffine();
        for (int k = 0; k < 2; k++) {
            Cpu* cp = k ? &cpu7 : &cpu9;
            u8* io = k ? io7 : io9;
            u16 ds = io[4] | (io[5] << 8);
            if ((ds & 0x20) && vcount == ((ds >> 8) | ((ds & 0x80) << 1))) irq(cp, 2);
            if (vcount == 192) {
                if (ds & 8) irq(cp, 0);
                dmaTrigger(cp, 1);
            }
        }
        if (vcount == 192) gxVblank();
        gxIrqCheck();
        inHblank = false;
        runCycles(1536);
        if (vcount < 192) drawLine(vcount);
        inHblank = true;
        if (io9[4] & 0x10) irq(&cpu9, 1);
        if (io7[4] & 0x10) irq(&cpu7, 1);
        if (vcount < 192) dmaTrigger(&cpu9, 2);
        runCycles(594);
    }
    inHblank = false;
    frameNum++;
}

int main(int argc, char** argv)
{
    if (argc < 2) {
        printf("usage: %s game.nds [--dump N]\n", argv[0]);
        return 1;
    }
    int dumpAt = -1;  // --dump N : run N frames, save shot.bmp and quit (for testing)
    if (argc >= 4 && strcmp(argv[2], "--dump") == 0) dumpAt = atoi(argv[3]);

    FILE* f = fopen(argv[1], "rb");
    if (!f) { printf("cant open %s\n", argv[1]); return 1; }
    fseek(f, 0, SEEK_END);
    romSize = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (romSize < 0x200) { printf("too small to be a rom??\n"); return 1; }
    rom = (u8*)malloc(romSize);
    fread(rom, 1, romSize, f);
    fclose(f);

    char savName[600];
    snprintf(savName, sizeof savName, "%s", argv[1]);
    char* dot = strrchr(savName, '.');
    if (dot) strcpy(dot, ".sav"); else strcat(savName, ".sav");
    loadSave(savName);

    u32 h[8];
    memcpy(h, rom + 0x20, 32);  // arm9 offset/entry/load/size then arm7
    printf("title: %.12s\n", (char*)rom);
    printf("arm9: offset %08X entry %08X load %08X size %X\n", h[0], h[1], h[2], h[3]);
    printf("arm7: offset %08X entry %08X load %08X size %X\n", h[4], h[5], h[6], h[7]);

    // "direct boot": do what the bios + firmware would do and jump straight into the game
    cpu9.num = 9;
    cpu7.num = 7;
    io9[0x247] = 3;  // all shared wram to arm7
    c = &cpu9;
    for (u32 i = 0; i < h[3]; i++) wr8(h[2] + i, rom[(h[0] + i) % romSize]);
    c = &cpu7;
    for (u32 i = 0; i < h[7]; i++) wr8(h[6] + i, rom[(h[4] + i) % romSize]);
    memcpy(&ram[0x3FFE00], rom, 0x170);  // header
    u32 chipId = (((romSize >> 20) - 1) << 8) | 0xC2;
    put32(&ram[0x3FF800], chipId); put32(&ram[0x3FF804], chipId);
    put32(&ram[0x3FFC00], chipId); put32(&ram[0x3FFC04], chipId);
    memcpy(&ram[0x3FF808], rom + 0x15E, 2); memcpy(&ram[0x3FFC08], rom + 0x15E, 2);  // header crc
    memcpy(&ram[0x3FF80A], rom + 0x6C, 2); memcpy(&ram[0x3FFC0A], rom + 0x6C, 2);    // secure area crc
    ram[0x3FF850] = 0x35; ram[0x3FF851] = 0x58;
    ram[0x3FFC10] = 0x35; ram[0x3FFC11] = 0x58;
    ram[0x3FFC30] = 0xFF; ram[0x3FFC31] = 0xFF;
    ram[0x3FFC40] = 1;  // booted from cart
    makeFirmware();
    makeBios();
    io9[0x300] = 1; io7[0x300] = 1;  // POSTFLG
    cpuReset(&cpu9, h[1]);
    cpuReset(&cpu7, h[5]);

    SDL_Init(SDL_INIT_VIDEO);
    SDL_Window* win = SDL_CreateWindow("nds emu", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 512, 768, 0);
    SDL_Renderer* ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED);
    SDL_Texture* tx = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, 256, 384);

    bool running = true;
    int frames = 0, totalFrames = 0;
    u32 lastTitle = SDL_GetTicks();
    while (running) {
        u32 frameStart = SDL_GetTicks();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) running = false;
            if (e.type == SDL_KEYDOWN || e.type == SDL_KEYUP) {
                int bit = -1, ext = -1;
                switch (e.key.keysym.sym) {
                case SDLK_x: bit = 0; break;       // A
                case SDLK_z: bit = 1; break;       // B
                case SDLK_RSHIFT: bit = 2; break;  // select
                case SDLK_RETURN: bit = 3; break;  // start
                case SDLK_RIGHT: bit = 4; break;
                case SDLK_LEFT: bit = 5; break;
                case SDLK_UP: bit = 6; break;
                case SDLK_DOWN: bit = 7; break;
                case SDLK_w: bit = 8; break;       // R
                case SDLK_q: bit = 9; break;       // L
                case SDLK_s: ext = 0; break;       // X
                case SDLK_a: ext = 1; break;       // Y
                case SDLK_ESCAPE: running = false; break;
                }
                bool down = e.type == SDL_KEYDOWN;
                if (bit >= 0) { if (down) keys &= ~(1 << bit); else keys |= 1 << bit; }
                if (ext >= 0) { if (down) extKeys &= ~(1 << ext); else extKeys |= 1 << ext; }
            }
        }
        int mx, my;
        u32 mb = SDL_GetMouseState(&mx, &my);
        if ((mb & SDL_BUTTON(SDL_BUTTON_LEFT)) && my / 2 >= 192) {
            touchX = mx / 2;
            touchY = my / 2 - 192;
            extKeys &= ~0x40;
        } else {
            touchX = touchY = -1;
            extKeys |= 0x40;
        }

        // NDSPRESS="2500:3,2700:0" holds key bit 3 (start) on frame 2500 etc, for testing without a keyboard
        if (const char* ps = getenv("NDSPRESS")) {
            keys = 0x3FF;
            int fr, bit;
            while (sscanf(ps, "%d:%d", &fr, &bit) == 2) {
                if (totalFrames >= fr && totalFrames < fr + 6) {
                    if (bit >= 100) { touchX = 128; touchY = 96; extKeys &= ~0x40; }  // 100 = touch the middle
                    else keys &= ~(1 << bit);
                }
                ps = strchr(ps, ',');
                if (!ps) break;
                ps++;
            }
        }

        profOn = getenv("NDSPROF");
        runFrame();

        SDL_UpdateTexture(tx, NULL, screen, 256 * 4);
        SDL_RenderClear(ren);
        SDL_RenderCopy(ren, tx, NULL, NULL);
        SDL_RenderPresent(ren);

        frames++;
        totalFrames++;
        if (getenv("NDSDEBUG") && totalFrames % 30 == 0) {
            printf("frame %d: arm9 pc=%08X cpsr=%08X halt=%d wait=%d ie=%08X if=%08X ime=%d | arm7 pc=%08X cpsr=%08X halt=%d wait=%d ie=%08X if=%08X ime=%d | dispcnt=%08X\n",
                   totalFrames, cpu9.r[15], cpu9.cpsr, cpu9.halted, cpu9.waiting, cpu9.ie, cpu9.iflag, cpu9.ime,
                   cpu7.r[15], cpu7.cpsr, cpu7.halted, cpu7.waiting, cpu7.ie, cpu7.iflag, cpu7.ime,
                   io9[0] | (io9[1] << 8) | (io9[2] << 16) | ((u32)io9[3] << 24));
            extern int irqCount[2][32];
            for (int k = 0; k < 2; k++) {
                printf("  irqs arm%d:", k ? 7 : 9);
                for (int i = 0; i < 32; i++) if (irqCount[k][i]) printf(" %d:%d", i, irqCount[k][i]);
                printf("\n");
            }
        }
        if (totalFrames % 300 == 0) saveFlush();
        if (const char* sh = getenv("NDSSHOTS")) {  // NDSSHOTS="100,200" saves shot100.bmp, shot200.bmp
            int fr;
            while (sscanf(sh, "%d", &fr) == 1) {
                if (fr == totalFrames) {
                    char name[64];
                    snprintf(name, sizeof name, "shot%d.bmp", fr);
                    SDL_Surface* shot = SDL_CreateRGBSurfaceFrom(screen, 256, 384, 32, 256 * 4, 0xFF0000, 0xFF00, 0xFF, 0xFF000000);
                    SDL_SaveBMP(shot, name);
                    SDL_FreeSurface(shot);
                }
                sh = strchr(sh, ',');
                if (!sh) break;
                sh++;
            }
        }
        if (totalFrames == dumpAt) {
            SDL_Surface* shot = SDL_CreateRGBSurfaceFrom(screen, 256, 384, 32, 256 * 4, 0xFF0000, 0xFF00, 0xFF, 0xFF000000);
            SDL_SaveBMP(shot, "shot.bmp");
            SDL_FreeSurface(shot);
            printf("saved shot.bmp, arm9 pc=%08X arm7 pc=%08X\n", cpu9.r[15], cpu7.r[15]);
            if (profOn) {
                for (int k = 0; k < 25; k++) {
                    int best = 0;
                    for (int i = 1; i < 4096; i++) if (profN[i] > profN[best]) best = i;
                    if (!profN[best]) break;
                    printf("prof %08X %u\n", profPc[best], profN[best]);
                    profN[best] = 0;
                }
            }
            if (getenv("NDSDEBUG")) {  // dump memory so I can look at it with objdump
                FILE* d = fopen("ram.bin", "wb"); fwrite(ram, 1, 4 << 20, d); fclose(d);
                d = fopen("wram7.bin", "wb"); fwrite(wram7, 1, 64 << 10, d); fclose(d);
                d = fopen("io9.bin", "wb"); fwrite(io9, 1, 0x2000, d); fclose(d);
                d = fopen("itcm.bin", "wb"); fwrite(itcm, 1, 0x8000, d); fclose(d);
                d = fopen("vram.bin", "wb"); fwrite(vram, 1, 0xA4000, d); fclose(d);
                d = fopen("oam.bin", "wb"); fwrite(oam, 1, 2048, d); fclose(d);
                for (int k = 0; k < 2; k++) {
                    Cpu* cp = k ? &cpu7 : &cpu9;
                    printf("arm%d regs:", cp->num);
                    for (int i = 0; i < 16; i++) printf(" %08X", cp->r[i]);
                    printf("\n");
                }
            }
            running = false;
        }
        if (SDL_GetTicks() - lastTitle >= 1000) {
            char t[80];
            snprintf(t, sizeof t, "nds emu - %d fps", frames);
            SDL_SetWindowTitle(win, t);
            frames = 0;
            lastTitle = SDL_GetTicks();
        }
        u32 took = SDL_GetTicks() - frameStart;
        if (dumpAt < 0 && took < 16) SDL_Delay(16 - took);
    }
    saveFlush();
    SDL_Quit();
    free(rom);
    return 0;
}
