/* Weapon fixes for high frame rates.
 *
 * 1. Bullet re-hit. Bullets (ZGEOM_Projectile) step (now-last)*velocity per frame and raycast
 *    that segment (0x4213A0). After penetrating a body they remember it in proj+0x68 so the
 *    next raycast ignores it, but 0x421558 clears that slot after every raycast. If a frame's
 *    step ends inside the body, the next frame's ray starts inside it and registers a second
 *    full hit. Shorter steps at high fps make that several times likelier. Removing the clear
 *    keeps the last penetrated object ignored until the bullet hits something else or is reused
 *    (every reset path zeroes +0x68).
 *
 * 2. Refire rounding. ZItemWeapon fires when elapsed ticks >= shot interval, with last = now
 *    (no carry), so the real interval rounds up to whole frames. At 60 fps that slows some
 *    weapons (800 rpm fires at 720); at 240 fps it barely rounds. We return an interval that is
 *    met after exactly ceil(60*I) frames-at-60 worth of time at any frame rate.
 *
 * Optional (Log=1): count bullet hits and repeated hits of the same target per second. */
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <math.h>
#include <string.h>
#include "ffhfr.h"

/* Sites come from g_sites (ffhfr.c): retail 0x421558 / 0x715D60 / 0x55E8B0 / 0x420B20. */
static BYTE rehit_orig[7] = { 0xC7, 0x46, 0x00, 0x00, 0x00, 0x00, 0x00 };   /* [2] = field offset */
static const BYTE rehit_nops[7] = { 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 };
static int rehit_ok, rehit_applied = -1;

typedef void (__fastcall *ProjHitFn)(void *proj, void *edx, void *ray);
static ProjHitFn proj_hit_tramp;
static int hits, repeat_hits;
/* Bullets are pooled, so the activation time (+0x84) tells two shots from the same slot apart. */
static struct { void *proj; DWORD target; DWORD act; DWORD tick; } recent[64];
static int recent_pos;

static float __fastcall hook_shot_interval(void *tmpl, void *edx)
{
    float I = *(float *)((char *)tmpl + 0xC0);
    (void)edx;
    if (!g_cfg.fix_refire || I <= 0.0f) return I;
    /* n = frames the original waits at 60 fps; fire once n/60 s minus half a tick have passed. */
    return ceilf(I * 60.0f - 0.02f) / 60.0f - 0.5f / 1024.0f;
}

static void __fastcall hook_proj_hit(void *proj, void *edx, void *ray)
{
    DWORD target = *(DWORD *)((char *)ray + g_sites->ray_hit_off);
    DWORD now = GetTickCount();
    DWORD act = *(DWORD *)((char *)proj + g_sites->proj_act_off);
    int i;
    hits++;
    for (i = 0; i < 64; i++)
        if (recent[i].proj == proj && recent[i].target == target && recent[i].act == act &&
            now - recent[i].tick < 500) {
            repeat_hits++;
            break;
        }
    recent[recent_pos].proj = proj;
    recent[recent_pos].target = target;
    recent[recent_pos].act = act;
    recent[recent_pos].tick = now;
    recent_pos = (recent_pos + 1) & 63;
    proj_hit_tramp(proj, edx, ray);
}

void weapon_stats(int *out_hits, int *out_repeats)
{
    *out_hits = hits; *out_repeats = repeat_hits;
    hits = repeat_hits = 0;
}

/* Called every frame: apply or undo the re-hit patch when the setting changes. */
void weapon_frame(void)
{
    int want = g_cfg.fix_bullet_rehit != 0;
    if (!rehit_ok || want == rehit_applied) return;
    memcpy(AT(g_sites->rehit), want ? rehit_nops : rehit_orig, 7);
    FlushInstructionCache(GetCurrentProcess(), AT(g_sites->rehit), 7);
    rehit_applied = want;
    logmsg("weapon: bullet re-hit fix %s\n", want ? "on" : "off");
}

static void install_hit_counter(void)
{
    const BYTE *head = g_sites->hit_head;
    int n = g_sites->hit_head_len, i;
    BYTE *fn = AT(g_sites->fn_proj_hit), *tramp;
    if (n < 5 || memcmp(fn, head, n) != 0) return;
    tramp = (BYTE *)VirtualAlloc(NULL, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!tramp || !make_writable(fn, n)) return;
    memcpy(tramp, head, n);                 /* the head instructions run unchanged from here */
    tramp[n] = 0xE9;
    *(DWORD *)(tramp + n + 1) = (DWORD)(fn + n) - (DWORD)(tramp + n + 5);
    proj_hit_tramp = (ProjHitFn)tramp;
    fn[0] = 0xE9;
    *(DWORD *)(fn + 1) = (DWORD)hook_proj_hit - (DWORD)(fn + 5);
    for (i = 5; i < n; i++) fn[i] = 0x90;
    FlushInstructionCache(GetCurrentProcess(), fn, n);
    logmsg("weapon: hit counter installed\n");
}

void weapon_install(void)
{
    float I, J;
    /* Self-check of the refire formula: 600 rpm (I = 0.1) waits 6 frames at 60 fps:
     * the threshold must be above 5 frames of ticks and at most 6. */
    I = 0.1f;
    J = ceilf(I * 60.0f - 0.02f) / 60.0f - 0.5f / 1024.0f;
    if (!(J * 1024.0f > 5.0f * 1024.0f / 60.0f && J <= 6.0f / 60.0f)) {
        logmsg("weapon: refire self-check failed\n");
        return;
    }

    rehit_orig[2] = g_sites->rehit_field;
    if (memcmp(AT(g_sites->rehit), rehit_orig, 7) == 0 && make_writable(AT(g_sites->rehit), 7)) {
        rehit_ok = 1;
        weapon_frame();
    } else {
        logmsg("weapon: re-hit byte guard failed\n");
    }

    if (*(DWORD *)AT(g_sites->vt_interval) == (DWORD)AT(g_sites->fn_interval) &&
        memcmp(AT(g_sites->fn_interval), "\xD9\x81\xC0\x00\x00\x00\xC3", 7) == 0 &&
        make_writable(AT(g_sites->vt_interval), 4)) {
        *(DWORD *)AT(g_sites->vt_interval) = (DWORD)hook_shot_interval;
        logmsg("weapon: refire hook installed\n");
    } else {
        logmsg("weapon: refire byte guard failed\n");
    }

    if (g_cfg.log) install_hit_counter();
}
