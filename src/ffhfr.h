/* Shared state for the Freedom Fighters high frame rate fix (dinput8.dll proxy). */
#pragma once
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Config {
    /* [ffhfr] high frame rate */
    float fps_limit;      /* 0 = uncapped */
    int   fix_hero;       /* rescale hero walk/run speed estimator by dt */
    int   fix_bullet_rehit; /* a bullet can't hit the same body twice across frames */
    int   fix_refire;     /* weapon refire timing identical at any frame rate */
    int   use_qpc;        /* read at startup only */
    int   log;            /* read at startup only */
    /* [ui] */
    int   ui_enable;      /* read at startup only */
    int   menu_key;
    float ui_scale;
} Config;

/* Patch sites of one supported Freedom.Exe build. All addresses are RVAs (module base + rva). */
typedef struct Sites {
    const char *name;
    DWORD stamp, image_size;          /* PE TimeDateStamp and SizeOfImage identify the build */
    /* timing */
    DWORD vt_update, fn_update;       /* ZSysInterfaceWintel vtable slot +0x15C -> ZSys::UpdateTime */
    DWORD sys_dt, sys_freq, sys_useqpc, sys_lastcount;   /* ZSysInterfaceWintel field offsets */
    DWORD cap_ja;                     /* 2-byte "ja" of the built-in 62.5 fps spin wait, 0 = none */
    /* hero walk/run speed estimator */
    DWORD hero_k_imm;                 /* imm32 holding 0.125f */
    const BYTE *hero_k_guard; int hero_k_guard_len, hero_k_guard_back;  /* bytes at imm - back */
    DWORD hero_K;                     /* retail: the 480.0f float; GOG: disp32 of "mulss xmm1,[8.0f]" */
    DWORD hero_K_orig;                /* GOG: rva of the shared 8.0f the disp32 points at */
    float hero_K_div;                 /* the game multiplies by hero_K_div * our cell (1 or 60) */
    /* weapons */
    DWORD rehit;                      /* "mov dword [esi+X], 0" (7 bytes) clearing the ignore-once ref */
    BYTE  rehit_field;                /* X */
    DWORD vt_interval, fn_interval;   /* ZItemTemplateWeapon vt+0x338 -> shot interval getter */
    DWORD fn_proj_hit;                /* projectile hit processing (optional hit counter) */
    const BYTE *hit_head; int hit_head_len;  /* position-independent head copied to the trampoline */
    int   ray_hit_off, proj_act_off;  /* ray: hit ref, projectile: activation time */
} Sites;

extern Config g_cfg;
extern volatile int g_menu_open;
extern char g_game_dir[MAX_PATH];   /* with trailing backslash */
extern const Sites *g_sites;        /* the detected build, NULL if unsupported */
extern BYTE *g_base;                /* Freedom.Exe module base */
#define AT(rva) (g_base + (rva))

void cfg_defaults(Config *c);
void cfg_save(void);
void logmsg(const char *fmt, ...);
int  make_writable(void *addr, SIZE_T len);

/* weapon.c */
void weapon_install(void);
void weapon_frame(void);
void weapon_stats(int *hits, int *repeats);

/* ui.cpp */
void ui_install(void);
void ui_on_dinput_created(void *dinput8);

#ifdef __cplusplus
}
#endif
