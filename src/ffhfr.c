/* Freedom Fighters (2003) high frame rate fix, loaded as a dinput8.dll proxy.
 * Frame-rate fixes (this file, weapon.c) + ImGui settings window (ui.cpp).
 * Supports two Freedom.Exe builds, picked from the PE header (see the Sites table and docs/RE.md):
 * the 2003 retail exe (3,706,880 bytes) and the 2021 GOG re-release (3,353,080 bytes, ASLR). */
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ffhfr.h"

static const BYTE retail_k_guard[] = { 0x68, 0x00, 0x00, 0x00, 0x3E };              /* push 0.125f */
static const BYTE gog_k_guard[] = { 0xC7, 0x04, 0x24, 0x00, 0x00, 0x00, 0x3E };     /* mov [esp], 0.125f */
static const BYTE retail_hit_head[] = { 0x6A, 0xFF, 0x68, 0x9B, 0xEE, 0x6E, 0x00 }; /* fixed base, imm ok */
static const BYTE gog_hit_head[] = { 0x55, 0x8B, 0xEC, 0x6A, 0xFF };                /* push ebp; mov ebp,esp; push -1 */

static const Sites builds[] = {
    {   "retail 2003", 0x21544C66, 0x4A6000,
        0x31A25C, 0x1D44C0, 0x4C, 0x5C, 0x27A5, 0x2CE0, 0,
        0xC57D1, retail_k_guard, sizeof retail_k_guard, 1, 0x3083C0, 0, 1.0f,
        0x21558, 0x68, 0x315D60, 0x15E8B0,
        0x20B20, retail_hit_head, sizeof retail_hit_head, 0x48, 0x84 },
    {   "GOG 2021", 0x6012DF0F, 0x44D000,
        0x277990, 0x20F70, 0x48, 0x58, 0x1E90, 0x23C6, 0x21E9E,
        0x1E5766, gog_k_guard, sizeof gog_k_guard, 3, 0x1E57CA, 0x280A5C, 60.0f,
        0xB8F7C, 0x65, 0x287254, 0x6EC60,
        0xBA2C0, gog_hit_head, sizeof gog_hit_head, 0x44, 0x81 },
};

typedef void (__fastcall *UpdateTimeFn)(void *sys, void *edx);
typedef HRESULT (WINAPI *DI8CreateFn)(HINSTANCE, DWORD, REFIID, LPVOID *, LPUNKNOWN);

Config g_cfg;
char g_game_dir[MAX_PATH];
static char ini_path[MAX_PATH];

const Sites *g_sites;
BYTE *g_base;
static UpdateTimeFn orig_update;
static float hero_K_cell = 8.0f;   /* GOG: the speed scale's 8.0f operand now points here */
static int patched, qpc_done;
static LARGE_INTEGER qpf, next_frame;
static HANDLE timer;
static FILE *logfile;

void logmsg(const char *fmt, ...)
{
    va_list ap;
    if (!logfile) return;
    va_start(ap, fmt); vfprintf(logfile, fmt, ap); va_end(ap);
    fflush(logfile);
}

int make_writable(void *addr, SIZE_T len)
{
    DWORD old;
    return VirtualProtect(addr, len, PAGE_EXECUTE_READWRITE, &old);
}

void cfg_defaults(Config *c)
{
    memset(c, 0, sizeof *c);
    c->fps_limit = 240.0f;
    c->fix_hero = 1;
    c->fix_bullet_rehit = 1;
    c->fix_refire = 1;
    c->use_qpc = 1;
    c->ui_enable = 1;
    c->menu_key = VK_INSERT;
    c->ui_scale = 1.5f;
}

static float ini_float(const char *sec, const char *key, float def)
{
    char buf[32], defs[32];
    sprintf(defs, "%g", def);
    GetPrivateProfileStringA(sec, key, defs, buf, sizeof buf, ini_path);
    return (float)atof(buf);
}

static int ini_int(const char *sec, const char *key, int def)
{
    char buf[32];
    GetPrivateProfileStringA(sec, key, "", buf, sizeof buf, ini_path);
    return buf[0] ? (int)strtol(buf, NULL, 0) : def;   /* accepts 0x56 as well as 86 */
}

static void cfg_load(Config *c)
{
    Config d;
    cfg_defaults(&d);
    c->fps_limit  = ini_float("ffhfr", "FpsLimit", d.fps_limit);
    c->fix_hero   = ini_int("ffhfr", "FixHeroSpeed", d.fix_hero);
    c->fix_bullet_rehit = ini_int("ffhfr", "FixBulletRehit", d.fix_bullet_rehit);
    c->fix_refire = ini_int("ffhfr", "FixRefire", d.fix_refire);
    c->use_qpc    = ini_int("ffhfr", "UseQPC", d.use_qpc);
    c->log        = ini_int("ffhfr", "Log", d.log);
    c->ui_enable  = ini_int("ui", "Enable", d.ui_enable);
    c->menu_key   = ini_int("ui", "MenuKey", d.menu_key);
    c->ui_scale   = ini_float("ui", "Scale", d.ui_scale);
}

static void put_float(const char *sec, const char *key, float v)
{
    char buf[32];
    sprintf(buf, "%g", v);
    WritePrivateProfileStringA(sec, key, buf, ini_path);
}

static void put_int(const char *sec, const char *key, int v, int hex)
{
    char buf[32];
    sprintf(buf, hex ? "0x%02X" : "%d", v);
    WritePrivateProfileStringA(sec, key, buf, ini_path);
}

void cfg_save(void)
{
    const Config *c = &g_cfg;
    put_float("ffhfr", "FpsLimit", c->fps_limit);
    put_int("ffhfr", "FixHeroSpeed", c->fix_hero, 0);
    put_int("ffhfr", "FixBulletRehit", c->fix_bullet_rehit, 0);
    put_int("ffhfr", "FixRefire", c->fix_refire, 0);
    put_int("ffhfr", "UseQPC", c->use_qpc, 0);
    put_int("ffhfr", "Log", c->log, 0);
    put_int("ui", "Enable", c->ui_enable, 0);
    put_int("ui", "MenuKey", c->menu_key, 1);
    put_float("ui", "Scale", c->ui_scale);
    logmsg("settings saved\n");
}

/* Steady state of v = (v + u*dt) * k is |v| = u*dt*k/(1-k). Pick K so K*|v| equals what
 * the game computes at 60 fps (480/7/60 * u). At dt = 1/60 this gives k = 0.125, K = 480. */
static void hero_coeffs(float dt, float *k, float *K)
{
    float r = dt * 60.0f;
    if (r < 0.01f) r = 0.01f;   /* paused frame: dt is 0 and so is the displacement */
    *k = powf(0.125f, r);
    *K = (480.0f / 7.0f) * (1.0f - *k) / (*k * r);
}

static void limit_frame(void)
{
    LARGE_INTEGER now;
    LONGLONG period = (LONGLONG)(qpf.QuadPart / g_cfg.fps_limit);
    QueryPerformanceCounter(&now);
    if (next_frame.QuadPart == 0 || now.QuadPart - next_frame.QuadPart > period)
        next_frame.QuadPart = now.QuadPart;           /* first frame or fell behind: resync */
    next_frame.QuadPart += period;
    for (;;) {
        LONGLONG left;
        QueryPerformanceCounter(&now);
        left = next_frame.QuadPart - now.QuadPart;
        if (left <= 0) break;
        if (timer && left > qpf.QuadPart / 1000) {    /* sleep all but the last ~1 ms, then spin */
            LARGE_INTEGER due;
            due.QuadPart = -((left - qpf.QuadPart / 1000) * 10000000 / qpf.QuadPart);
            SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE);
            WaitForSingleObject(timer, INFINITE);
        } else {
            YieldProcessor();
        }
    }
}

static void __fastcall hook_update_time(void *sys, void *edx)
{
    static int frames;
    static LARGE_INTEGER last_log;
    char *s = (char *)sys;

    if (g_cfg.fps_limit >= 10.0f) limit_frame();
    else next_frame.QuadPart = 0;

    if (g_cfg.use_qpc && !qpc_done) {   /* seed the game's own QPC path so the first delta is sane */
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        *(float *)(s + g_sites->sys_freq) = (float)qpf.QuadPart;
        *(LONGLONG *)(s + g_sites->sys_lastcount) = now.QuadPart;
        *(BYTE *)(s + g_sites->sys_useqpc) = 1;
        qpc_done = 1;
        logmsg("switched game timer to QPC, freq %lld\n", qpf.QuadPart);
    }

    orig_update(sys, edx);

    {
        float k = 0.125f, K = 480.0f;   /* the originals, restored when the fix is off */
        if (g_cfg.fix_hero) hero_coeffs(*(float *)(s + g_sites->sys_dt), &k, &K);
        *(float *)AT(g_sites->hero_k_imm) = k;
        if (g_sites->hero_K_orig) hero_K_cell = K / g_sites->hero_K_div;   /* GOG: 60 * cell */
        else *(float *)AT(g_sites->hero_K) = K;
    }

    weapon_frame();

    if (logfile) {
        LARGE_INTEGER now;
        frames++;
        QueryPerformanceCounter(&now);
        if (now.QuadPart - last_log.QuadPart >= qpf.QuadPart) {
            int h, rh;
            weapon_stats(&h, &rh);
            logmsg("fps %d  dt %.4f  k %.4f  K %.1f  bullet hits %d (repeat %d)\n", frames,
                   *(float *)(s + g_sites->sys_dt), *(float *)AT(g_sites->hero_k_imm),
                   g_sites->hero_K_orig ? hero_K_cell * g_sites->hero_K_div : *(float *)AT(g_sites->hero_K), h, rh);
            frames = 0;
            last_log = now;
        }
    }
}

/* Pick the build from the loaded exe's PE header, then check its code bytes before patching. */
static const Sites *detect_build(void)
{
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)g_base;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(g_base + dos->e_lfanew);
    int i;
    for (i = 0; i < (int)(sizeof builds / sizeof builds[0]); i++)
        if (nt->FileHeader.TimeDateStamp == builds[i].stamp && nt->OptionalHeader.SizeOfImage == builds[i].image_size)
            return &builds[i];
    logmsg("exe: unknown build (stamp %08lx, image size %lx)\n", nt->FileHeader.TimeDateStamp,
           nt->OptionalHeader.SizeOfImage);
    return NULL;
}

static int is_known_exe(const Sites *b)
{
    __try {
        if (*(DWORD *)AT(b->vt_update) != (DWORD)AT(b->fn_update)) return 0;
        if (memcmp(AT(b->hero_k_imm - b->hero_k_guard_back), b->hero_k_guard, b->hero_k_guard_len)) return 0;
        if (b->hero_K_orig) {   /* GOG: "mulss xmm1,[8.0f]" whose operand we redirect */
            if (*(DWORD *)AT(b->hero_K) != (DWORD)AT(b->hero_K_orig) || *(float *)AT(b->hero_K_orig) != 8.0f) return 0;
        } else if (*(float *)AT(b->hero_K) != 480.0f) return 0;
        if (b->cap_ja && memcmp(AT(b->cap_ja), "\x77\xC0", 2)) return 0;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static void install(void)
{
    char *name;
    float k, K;

    GetModuleFileNameA(NULL, g_game_dir, MAX_PATH);
    name = strrchr(g_game_dir, '\\');
    if (name) name[1] = 0; else g_game_dir[0] = 0;
    sprintf(ini_path, "%sffhfr.ini", g_game_dir);
    cfg_load(&g_cfg);
    if (g_cfg.log) {
        char path[MAX_PATH];
        sprintf(path, "%sffhfr.log", g_game_dir);
        logfile = fopen(path, "w");
    }
    QueryPerformanceFrequency(&qpf);

    hero_coeffs(1.0f / 60.0f, &k, &K);   /* self-check: 60 fps must reproduce the original */
    if (fabsf(k - 0.125f) > 1e-6f || fabsf(K - 480.0f) > 1e-2f) {
        logmsg("self-check failed k=%f K=%f, not patching\n", k, K);
        return;
    }
    g_base = (BYTE *)GetModuleHandleA(NULL);
    g_sites = detect_build();
    if (!g_sites || !is_known_exe(g_sites)) {   /* only patch the builds these sites were mapped from */
        logmsg("unknown Freedom.Exe build, not patching\n");
        g_sites = NULL;
        return;
    }
    logmsg("exe: %s, base %p\n", g_sites->name, g_base);

    /* The widescreen fix (ffw.dll) patches fixed retail addresses, so it must never load into the
     * GOG build (it crashes it at startup). It is normally loaded by its own d3d8.dll proxy; if
     * another d3d8.dll (dgVoodoo, d3d8to9...) replaced that proxy, load it here, retail only. */
    if (g_sites == &builds[0]) {
        char ffw[MAX_PATH];
        sprintf(ffw, "%sffw.dll", g_game_dir);
        if (GetFileAttributesA(ffw) != INVALID_FILE_ATTRIBUTES && !GetModuleHandleA("ffw.dll"))
            logmsg("widescreen fix ffw.dll %s\n", LoadLibraryA(ffw) ? "loaded" : "failed to load");
    }
    orig_update = (UpdateTimeFn)AT(g_sites->fn_update);

    timer = CreateWaitableTimerExW(NULL, NULL, 0x2 /* HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    if (!timer) timer = CreateWaitableTimerW(NULL, FALSE, NULL);

    if (!make_writable(AT(g_sites->hero_k_imm), 4) || !make_writable(AT(g_sites->hero_K), 4) ||
        !make_writable(AT(g_sites->vt_update), 4) || (g_sites->cap_ja && !make_writable(AT(g_sites->cap_ja), 2))) {
        logmsg("VirtualProtect failed, not patching\n");
        return;
    }
    if (g_sites->hero_K_orig) *(DWORD *)AT(g_sites->hero_K) = (DWORD)&hero_K_cell;
    if (g_sites->cap_ja) {   /* GOG: the frame loop spins until 16 ms have passed; our limiter owns the rate */
        memcpy(AT(g_sites->cap_ja), "\x90\x90", 2);
        FlushInstructionCache(GetCurrentProcess(), AT(g_sites->cap_ja), 2);
        logmsg("removed the built-in 62.5 fps cap\n");
    }
    *(DWORD *)AT(g_sites->vt_update) = (DWORD)hook_update_time;
    patched = 1;
    logmsg("installed: FpsLimit %.2f FixHeroSpeed %d UseQPC %d\n",
           g_cfg.fps_limit, g_cfg.fix_hero, g_cfg.use_qpc);

    weapon_install();
    if (g_cfg.ui_enable) ui_install();
}

HRESULT WINAPI Proxy_DirectInput8Create(HINSTANCE inst, DWORD ver, REFIID iid,
                                        LPVOID *out, LPUNKNOWN outer)
{
    static DI8CreateFn real;
    HRESULT hr;
    if (!real) {
        char path[MAX_PATH];
        GetSystemDirectoryA(path, MAX_PATH);   /* SysWOW64 for a 32-bit process */
        strcat(path, "\\dinput8.dll");
        real = (DI8CreateFn)GetProcAddress(LoadLibraryA(path), "DirectInput8Create");
        if (!real) return E_FAIL;
    }
    hr = real(inst, ver, iid, out, outer);
    if (SUCCEEDED(hr) && patched && g_cfg.ui_enable && out && *out) ui_on_dinput_created(*out);
    return hr;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(h);
        install();
    }
    return TRUE;
}
