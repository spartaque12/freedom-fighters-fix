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

#define REHIT_CLEAR      0x421558   /* mov dword ptr [esi+0x68], 0 (7 bytes) */
#define VT_SHOT_INTERVAL 0x715D60   /* ZItemTemplateWeapon vt+0x338 */
#define FN_SHOT_INTERVAL 0x55E8B0   /* fld [ecx+0xC0]; ret */
#define FN_PROJ_HIT      0x420B20   /* ZGEOM_Projectile hit processing, thiscall(proj, ray*), ret 4 */

static const BYTE rehit_orig[7] = { 0xC7, 0x46, 0x68, 0x00, 0x00, 0x00, 0x00 };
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
    DWORD target = *(DWORD *)((char *)ray + 0x48);
    DWORD now = GetTickCount();
    DWORD act = *(DWORD *)((char *)proj + 0x84);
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
    memcpy((void *)REHIT_CLEAR, want ? rehit_nops : rehit_orig, 7);
    FlushInstructionCache(GetCurrentProcess(), (void *)REHIT_CLEAR, 7);
    rehit_applied = want;
    logmsg("weapon: bullet re-hit fix %s\n", want ? "on" : "off");
}

static void install_hit_counter(void)
{
    static const BYTE head[7] = { 0x6A, 0xFF, 0x68, 0x9B, 0xEE, 0x6E, 0x00 };   /* push -1; push imm32 */
    BYTE *tramp;
    if (memcmp((void *)FN_PROJ_HIT, head, 7) != 0) return;
    tramp = (BYTE *)VirtualAlloc(NULL, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!tramp || !make_writable(FN_PROJ_HIT, 7)) return;
    memcpy(tramp, head, 7);                                     /* both instructions are position-independent */
    tramp[7] = 0xE9;
    *(DWORD *)(tramp + 8) = (FN_PROJ_HIT + 7) - (DWORD)(tramp + 12);
    proj_hit_tramp = (ProjHitFn)tramp;
    *(BYTE *)FN_PROJ_HIT = 0xE9;
    *(DWORD *)(FN_PROJ_HIT + 1) = (DWORD)hook_proj_hit - (FN_PROJ_HIT + 5);
    *(BYTE *)(FN_PROJ_HIT + 5) = 0x90;
    *(BYTE *)(FN_PROJ_HIT + 6) = 0x90;
    FlushInstructionCache(GetCurrentProcess(), (void *)FN_PROJ_HIT, 7);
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

    if (memcmp((void *)REHIT_CLEAR, rehit_orig, 7) == 0 && make_writable(REHIT_CLEAR, 7)) {
        rehit_ok = 1;
        weapon_frame();
    } else {
        logmsg("weapon: re-hit byte guard failed\n");
    }

    if (*(DWORD *)VT_SHOT_INTERVAL == FN_SHOT_INTERVAL &&
        memcmp((void *)FN_SHOT_INTERVAL, "\xD9\x81\xC0\x00\x00\x00\xC3", 7) == 0 &&
        make_writable(VT_SHOT_INTERVAL, 4)) {
        *(DWORD *)VT_SHOT_INTERVAL = (DWORD)hook_shot_interval;
        logmsg("weapon: refire hook installed\n");
    } else {
        logmsg("weapon: refire byte guard failed\n");
    }

    if (g_cfg.log) install_hit_counter();
}
