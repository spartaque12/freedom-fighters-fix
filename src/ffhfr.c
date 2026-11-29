/* Freedom Fighters (2003) high frame rate fix, loaded as a dinput8.dll proxy.
 * Frame-rate fixes (this file, weapon.c) + ImGui settings window (ui.cpp).
 * Addresses are for Freedom.Exe 3,706,880 bytes, base 0x400000 (see docs/RE.md). */
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ffhfr.h"

#define VT_UPDATETIME   0x71A25C  /* ZSysInterfaceWintel vtable slot -> ZSys::UpdateTime */
#define FN_UPDATETIME   0x5D44C0
#define HERO_K_IMM      0x4C57D1  /* imm32 of "push 0x3E000000" (0.125f) in ZFFHeroMovement::Step */
#define HERO_SPEED_SCL  0x7083C0  /* 480.0f, only reader is 0x4C5808 */
#define SYS_FREQ        0x5C      /* float counter frequency */
#define SYS_DT          0x4C      /* float frame dt = ticks/1024 */
#define SYS_USEQPC      0x27A5    /* byte */
#define SYS_LASTCOUNT   0x2CE0    /* int64 */

typedef void (__fastcall *UpdateTimeFn)(void *sys, void *edx);
typedef HRESULT (WINAPI *DI8CreateFn)(HINSTANCE, DWORD, REFIID, LPVOID *, LPUNKNOWN);

Config g_cfg;
char g_game_dir[MAX_PATH];
static char ini_path[MAX_PATH];

static const UpdateTimeFn orig_update = (UpdateTimeFn)FN_UPDATETIME;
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

int make_writable(DWORD addr, SIZE_T len)
{
    DWORD old;
    return VirtualProtect((void *)addr, len, PAGE_EXECUTE_READWRITE, &old);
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
        *(float *)(s + SYS_FREQ) = (float)qpf.QuadPart;
        *(LONGLONG *)(s + SYS_LASTCOUNT) = now.QuadPart;
        *(BYTE *)(s + SYS_USEQPC) = 1;
        qpc_done = 1;
        logmsg("switched game timer to QPC, freq %lld\n", qpf.QuadPart);
    }

    orig_update(sys, edx);

    {
        float k = 0.125f, K = 480.0f;   /* the originals, restored when the fix is off */
        if (g_cfg.fix_hero) hero_coeffs(*(float *)(s + SYS_DT), &k, &K);
        *(float *)HERO_K_IMM = k;
        *(float *)HERO_SPEED_SCL = K;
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
                   *(float *)(s + SYS_DT), *(float *)HERO_K_IMM, *(float *)HERO_SPEED_SCL, h, rh);
            frames = 0;
            last_log = now;
        }
    }
}

static int is_known_exe(void)
{
    __try {
        return *(DWORD *)VT_UPDATETIME == FN_UPDATETIME &&
               memcmp((void *)(HERO_K_IMM - 1), "\x68\x00\x00\x00\x3E", 5) == 0 &&
               *(float *)HERO_SPEED_SCL == 480.0f;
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

    /* The widescreen fix (ffw.dll) is normally loaded by its d3d8.dll proxy. If another d3d8.dll
     * (dgVoodoo, d3d8to9...) replaced that proxy, load it here. Otherwise this is a no-op. */
    {
        char ffw[MAX_PATH];
        sprintf(ffw, "%sffw.dll", g_game_dir);
        if (GetFileAttributesA(ffw) != INVALID_FILE_ATTRIBUTES && !GetModuleHandleA("ffw.dll"))
            logmsg("widescreen fix ffw.dll %s\n", LoadLibraryA(ffw) ? "loaded" : "failed to load");
    }

    hero_coeffs(1.0f / 60.0f, &k, &K);   /* self-check: 60 fps must reproduce the original */
    if (fabsf(k - 0.125f) > 1e-6f || fabsf(K - 480.0f) > 1e-2f) {
        logmsg("self-check failed k=%f K=%f, not patching\n", k, K);
        return;
    }
    if (!is_known_exe()) {   /* only patch the exe these addresses were mapped from */
        logmsg("unknown Freedom.Exe build, not patching\n");
        return;
    }

    timer = CreateWaitableTimerExW(NULL, NULL, 0x2 /* HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    if (!timer) timer = CreateWaitableTimerW(NULL, FALSE, NULL);

    if (!make_writable(HERO_K_IMM, 4) || !make_writable(HERO_SPEED_SCL, 4) ||
        !make_writable(VT_UPDATETIME, 4)) {
        logmsg("VirtualProtect failed, not patching\n");
        return;
    }
    *(DWORD *)VT_UPDATETIME = (DWORD)hook_update_time;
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
