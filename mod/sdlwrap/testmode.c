/* testmode.c - test mode (DR_TEST=1, set by mod\test\dr.ps1).
 *
 * The helper finds test processes by the marker <DR_TEST_DIR>\dr-test-<pid>.run and talks to them with files:
 *   dr-test-<pid>.shot   holds a path: the next presented frame is saved there as a BMP (what the player sees)
 *   dr-test-<pid>.frame  holds a path: the game's own 640x480 frame before scaling (for menu signatures)
 *   dr-test-<pid>.keys   lines "<SDL key sym> <scancode> [<hold ms> [<pause ms>]]": keys handed to the game
 *                        through SDL_PollEvent. The user's real keyboard and mouse are never touched.
 *   dr-test-<pid>.mouse  lines "<x> <y>": window client points; the log gets them in frame coordinates
 *                        (scale.c's mapping, as SDL_PollEvent applies it to mouse events)
 *   dr-test-<pid>.size   "<w>x<h>": the window is resized to that inside size, as a user dragging its edge
 *   dr-test-<pid>.compare lines "<scaling> <path>": the current frame drawn again in that scaling mode (hq,
 *                        sharp, ...) and saved there as a BMP, all in one present (the same game frame)
 * The request file is deleted when it is done.
 */
#include "dronline.h"
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char g_marker[MAX_PATH], g_shot[MAX_PATH], g_frame[MAX_PATH], g_keys[MAX_PATH], g_mouse[MAX_PATH], g_size[MAX_PATH], g_compare[MAX_PATH];
static DWORD g_last_check;
static char g_compare_req[2048];   /* a .compare request, done at the next GL present */

static void remove_marker(void) { DeleteFileA(g_marker); }

/* a crash: where (dr.exe's return address on the stack tells who called a bad pointer) */
static LONG WINAPI on_crash(EXCEPTION_POINTERS *e)
{
    DWORD code = e->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION && code != EXCEPTION_INT_DIVIDE_BY_ZERO) return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT *c = e->ContextRecord;
    DWORD *sp = (DWORD *)c->Esp;
    dr_log("CRASH 0x%08lx at eip %08lx (esp %08lx: %08lx %08lx %08lx %08lx) eax %08lx ebx %08lx ecx %08lx edx %08lx esi %08lx edi %08lx ebp %08lx",
           code, c->Eip, c->Esp, sp[0], sp[1], sp[2], sp[3], c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp);
    char trail[512]; int n = 0, k = 0;
    for (int i = 0; i < 256 && k < 16; i++) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(sp + i, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT) break;
        if (sp[i] >= 0x401000 && sp[i] < 0x441000) { n += snprintf(trail + n, sizeof trail - n, " [%d]%08lx", i, sp[i]); k++; }
    }
    dr_log("  dr.exe code addresses on the stack:%s", k ? trail : " none");
    return EXCEPTION_CONTINUE_SEARCH;
}

/* Silent: FMOD's "no sound" output. The game still thinks it has sound (its own -nosound switch crashes the
 * game when a key skips the intro, a bug of the 2009 port), but nothing reaches the speakers. */
typedef signed char (__stdcall *fsinit_fn)(int, int, unsigned);
static fsinit_fn real_fsinit;
static signed char __stdcall my_fsinit(int rate, int channels, unsigned flags)
{
    HMODULE fm = GetModuleHandleA("fmod.dll");
    signed char (__stdcall *set_output)(int) = fm ? (void *)GetProcAddress(fm, "_FSOUND_SetOutput@4") : NULL;
    if (set_output) set_output(0);                       /* FSOUND_OUTPUT_NOSOUND */
    signed char r = real_fsinit(rate, channels, flags);
    dr_log("test: FSOUND_Init with no sound output = %d", r);
    return r;
}

/* and every volume the game sets is 0, should the no-sound output ever be ignored */
typedef signed char (__stdcall *setvol_fn)(int, int);
static setvol_fn real_fsvol, real_fmvol;
static signed char __stdcall my_fsvol(int ch, int vol) { (void)vol; return real_fsvol(ch, 0); }
static signed char __stdcall my_fmvol(int mod, int vol) { (void)vol; return real_fmvol(mod, 0); }

void test_init(void)
{
    HMODULE exe = GetModuleHandleA(NULL);
    real_fsinit = (fsinit_fn)iat_patch(exe, "fmod.dll", "_FSOUND_Init@12", (void *)my_fsinit);
    real_fsvol = (setvol_fn)iat_patch(exe, "fmod.dll", "_FSOUND_SetVolume@8", (void *)my_fsvol);
    real_fmvol = (setvol_fn)iat_patch(exe, "fmod.dll", "_FMUSIC_SetMasterVolume@8", (void *)my_fmvol);
    if (!real_fsinit || !real_fsvol || !real_fmvol) {
        dr_log("test: FMOD imports not found, cannot silence the game: stopping");
        ExitProcess(3);
    }
    char dir[MAX_PATH] = "";
    if (!GetEnvironmentVariableA("DR_TEST_DIR", dir, sizeof dir) || !dir[0]) snprintf(dir, sizeof dir, "%s", g_game_dir);
    DWORD pid = GetCurrentProcessId();
    snprintf(g_marker, sizeof g_marker, "%s\\dr-test-%lu.run", dir, pid);
    snprintf(g_shot, sizeof g_shot, "%s\\dr-test-%lu.shot", dir, pid);
    snprintf(g_frame, sizeof g_frame, "%s\\dr-test-%lu.frame", dir, pid);
    snprintf(g_keys, sizeof g_keys, "%s\\dr-test-%lu.keys", dir, pid);
    snprintf(g_mouse, sizeof g_mouse, "%s\\dr-test-%lu.mouse", dir, pid);
    snprintf(g_size, sizeof g_size, "%s\\dr-test-%lu.size", dir, pid);
    snprintf(g_compare, sizeof g_compare, "%s\\dr-test-%lu.compare", dir, pid);
    FILE *f = fopen(g_marker, "w"); if (f) { fprintf(f, "%lu\n", pid); fclose(f); }
    atexit(remove_marker);
    AddVectoredExceptionHandler(0, on_crash);
    dr_log("test mode: requests in %s", dir);
}

static BOOL read_request(const char *req, char *out, size_t cap)
{
    FILE *f = fopen(req, "rb");
    if (!f) return FALSE;
    size_t n = fread(out, 1, cap - 1, f); out[n] = 0; fclose(f);
    while (n && (out[n - 1] == '\r' || out[n - 1] == '\n' || out[n - 1] == ' ')) out[--n] = 0;
    return TRUE;
}

static BOOL save_bmp(const char *path, int w, int h, const uint8_t *bgr_bottom_up, int stride)
{
    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    BITMAPFILEHEADER bf = { 0x4D42, (DWORD)(sizeof bf + sizeof(BITMAPINFOHEADER) + stride * h), 0, 0, sizeof bf + sizeof(BITMAPINFOHEADER) };
    BITMAPINFOHEADER bi = { sizeof bi, w, h, 1, 24, BI_RGB, 0, 0, 0, 0, 0 };
    DWORD wr; WriteFile(f, &bf, sizeof bf, &wr, NULL); WriteFile(f, &bi, sizeof bi, &wr, NULL);
    WriteFile(f, bgr_bottom_up, stride * h, &wr, NULL);
    CloseHandle(f);
    return TRUE;
}

/* checks the request files at most 10 times a second; returns the shot path when one is asked for */
static BOOL poll_requests(char *shot, size_t cap)
{
    DWORD now = GetTickCount();
    if (now - g_last_check < 100) return FALSE;
    g_last_check = now;
    char p[MAX_PATH];
    if (read_request(g_frame, p, sizeof p)) {
        BOOL ok = overlay_save_frame(p);
        dr_log("test: frame -> %s%s", p, ok ? "" : " (no frame yet)");
        DeleteFileA(g_frame);
    }
    if (read_request(g_mouse, p, sizeof p)) {
        for (char *l = strtok(p, "\r\n"); l; l = strtok(NULL, "\r\n")) {
            int wx, wy, fx = -1, fy = -1;
            if (sscanf(l, "%d %d", &wx, &wy) == 2) {
                BOOL ok = scale_window_to_frame(wx, wy, &fx, &fy);
                dr_log("test: mouse %d,%d -> %d,%d%s", wx, wy, fx, fy, ok ? "" : " (no frame yet)");
            }
        }
        DeleteFileA(g_mouse);
    }
    if (read_request(g_size, p, sizeof p)) {
        int w, h;
        if (sscanf(p, "%dx%d", &w, &h) == 2) scale_resize_client(w, h);
        DeleteFileA(g_size);
    }
    if (read_request(g_compare, g_compare_req, sizeof g_compare_req)) DeleteFileA(g_compare);
    return read_request(g_shot, shot, cap);
}

static void read_back(const char *p, int w, int h)
{
    int stride = (w * 3 + 3) & ~3;
    uint8_t *b = malloc((size_t)stride * h);
    if (!b) return;
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadBuffer(GL_BACK);
    glReadPixels(0, 0, w, h, 0x80E0 /* GL_BGR */, GL_UNSIGNED_BYTE, b);   /* bottom-up, as a BMP wants */
    save_bmp(p, w, h, b, stride);
    free(b);
}

void test_frame_gl(int w, int h)
{
    char p[MAX_PATH];
    BOOL shot = poll_requests(p, sizeof p);
    if (w <= 0 || h <= 0) return;
    if (g_compare_req[0]) {             /* the same frame in other scaling modes, then the normal picture again */
        for (char *l = strtok(g_compare_req, "\r\n"); l; l = strtok(NULL, "\r\n")) {
            char mode[32], path[MAX_PATH];
            if (sscanf(l, "%31s %259[^\r\n]", mode, path) != 2) continue;
            int cw = w, ch = h;
            scale_redraw(mode, &cw, &ch);
            overlay_gl(cw, ch);
            read_back(path, cw, ch);
            dr_log("test: compare %s %dx%d -> %s", mode, cw, ch, path);
        }
        g_compare_req[0] = 0;
        scale_redraw(NULL, &w, &h);
        overlay_gl(w, h);
    }
    if (!shot) return;
    read_back(p, w, h);
    dr_log("test: screenshot %dx%d -> %s", w, h, p);
    DeleteFileA(g_shot);
}

void test_frame_surface(SDL_Surface *s)
{
    char p[MAX_PATH];
    if (!poll_requests(p, sizeof p) || !s->pixels || !s->format) return;
    int w = s->w, h = s->h, stride = (w * 3 + 3) & ~3;
    uint8_t *b = malloc((size_t)stride * h);
    if (!b) return;
    SDL_PixelFormat *f = s->format;
    for (int y = 0; y < h; y++) {
        uint8_t *o = b + (size_t)(h - 1 - y) * stride;
        for (int x = 0; x < w; x++) {
            const uint8_t *q = (const uint8_t *)s->pixels + y * s->pitch + x * f->BytesPerPixel;
            uint32_t v = f->BytesPerPixel == 2 ? *(const uint16_t *)q : f->BytesPerPixel == 3 ? (uint32_t)(q[0] | q[1] << 8 | q[2] << 16) : *(const uint32_t *)q;
            o[x * 3 + 2] = (uint8_t)(((v & f->Rmask) >> f->Rshift) << f->Rloss);
            o[x * 3 + 1] = (uint8_t)(((v & f->Gmask) >> f->Gshift) << f->Gloss);
            o[x * 3 + 0] = (uint8_t)(((v & f->Bmask) >> f->Bshift) << f->Bloss);
        }
    }
    save_bmp(p, w, h, b, stride);
    free(b);
    dr_log("test: screenshot %dx%d (software) -> %s", w, h, p);
    DeleteFileA(g_shot);
}

/* ---------------------------------------------------------------- scripted keys */

typedef struct { int sym, scan; DWORD hold, pause; } Step;
static Step g_steps[256];
static int g_nsteps, g_step, g_phase;     /* phase 0: press next, 1: release due, 2: pause */
static DWORD g_due, g_last_keys;

int test_poll(SDL_Event *ev)
{
    DWORD now = GetTickCount();
    if (g_step >= g_nsteps && now - g_last_keys > 100) {
        g_last_keys = now;
        FILE *f = fopen(g_keys, "rb");
        if (f) {
            char line[128]; g_nsteps = 0; g_step = 0; g_phase = 0; g_due = now;
            while (fgets(line, sizeof line, f) && g_nsteps < 256) {
                Step s = { 0, 0, 120, 300 };
                if (sscanf(line, "%d %d %lu %lu", &s.sym, &s.scan, &s.hold, &s.pause) >= 2) g_steps[g_nsteps++] = s;
            }
            fclose(f);
            DeleteFileA(g_keys);
            dr_log("test: %d keys", g_nsteps);
        }
    }
    if (g_step >= g_nsteps || (int)(now - g_due) < 0) return 0;
    Step *s = &g_steps[g_step];
    memset(ev, 0, sizeof *ev);
    if (g_phase == 0) {
        ev->key.type = SDL_KEYDOWN; ev->key.state = 1;
        ev->key.keysym.sym = s->sym; ev->key.keysym.scancode = (uint8_t)s->scan;
        ev->key.keysym.unicode = (s->sym > 0 && s->sym < 128) ? (uint16_t)s->sym : 0;
        g_phase = 1; g_due = now + s->hold;
        return 1;
    }
    if (g_phase == 1) {
        ev->key.type = SDL_KEYUP; ev->key.state = 0;
        ev->key.keysym.sym = s->sym; ev->key.keysym.scancode = (uint8_t)s->scan;
        g_phase = 0; g_due = now + s->pause; g_step++;
        return 1;
    }
    return 0;
}
