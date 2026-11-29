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

extern Config g_cfg;
extern volatile int g_menu_open;
extern char g_game_dir[MAX_PATH];   /* with trailing backslash */

void cfg_defaults(Config *c);
void cfg_save(void);
void logmsg(const char *fmt, ...);
int  make_writable(DWORD addr, SIZE_T len);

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
