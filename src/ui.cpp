// In-game settings window (Dear ImGui) for the Freedom Fighters mod.
// - Direct3D 8: the exe's IAT entry for Direct3DCreate8 is redirected, then IDirect3D8::CreateDevice
//   and the device's Present/Reset are vtable-hooked. The window is drawn right before Present.
// - Input: the game reads mouse and keyboard through DirectInput 8, which this DLL proxies.
//   While the window is open, device reads are fed to ImGui and zeroed for the game.
//   Keyboard text input comes from the game window's messages.
#define _CRT_SECURE_NO_WARNINGS
#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <dinput.h>
#include "d3d8_msvc.h"
#include <stdio.h>
#include "imgui.h"
#include "imgui_internal.h"   // ImMin/ImMax/ImClamp
#include "backends/imgui_impl_win32.h"
#include "imgui_impl_dx8.h"
#include "ffhfr.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

extern "C" volatile int g_menu_open = 0;

// COM vtable slots (fixed by the D3D8 / DInput8 ABIs).
enum { D3D8_CREATEDEVICE = 15, DEV8_RESET = 14, DEV8_PRESENT = 15,
       DI8_CREATEDEVICE = 3, DID8_GETDEVICESTATE = 9, DID8_GETDEVICEDATA = 10 };

typedef IDirect3D8* (WINAPI *Direct3DCreate8Fn)(UINT);
typedef HRESULT (STDMETHODCALLTYPE *CreateDeviceFn)(IDirect3D8*, UINT, D3DDEVTYPE, HWND, DWORD,
                                                    D3DPRESENT_PARAMETERS*, IDirect3DDevice8**);
typedef HRESULT (STDMETHODCALLTYPE *PresentFn)(IDirect3DDevice8*, const RECT*, const RECT*, HWND, const RGNDATA*);
typedef HRESULT (STDMETHODCALLTYPE *ResetFn)(IDirect3DDevice8*, D3DPRESENT_PARAMETERS*);
typedef HRESULT (STDMETHODCALLTYPE *DICreateDeviceFn)(void*, REFGUID, void**, LPUNKNOWN);
typedef HRESULT (STDMETHODCALLTYPE *GetDeviceStateFn)(void*, DWORD, LPVOID);
typedef HRESULT (STDMETHODCALLTYPE *GetDeviceDataFn)(void*, DWORD, LPDIDEVICEOBJECTDATA, LPDWORD, DWORD);

static Direct3DCreate8Fn real_d3dcreate;
static CreateDeviceFn real_createdevice;
static PresentFn real_present;
static ResetFn real_reset;
static DICreateDeviceFn real_di_createdevice;
static GetDeviceStateFn real_getstate;
static GetDeviceDataFn real_getdata;

static HWND game_hwnd;
static WNDPROC real_wndproc;
static IDirect3DDevice8* ui_device;
static bool imgui_ready;
static void* di_mouse;
static void* di_keyboard;

// Mouse state for ImGui, accumulated from DirectInput while the menu is open.
static float mouse_x, mouse_y, mouse_wheel;
static bool mouse_btn[3];

static ImGuiStyle base_style;
static float applied_scale;

// ---------------------------------------------------------------------------------------
// Hook helpers

static void* swap_vtable_slot(void* obj, int slot, void* fn)
{
    void** vt = *(void***)obj;
    if (vt[slot] == fn) return nullptr;   // already ours
    DWORD old;
    VirtualProtect(&vt[slot], sizeof(void*), PAGE_EXECUTE_READWRITE, &old);
    void* prev = vt[slot];
    vt[slot] = fn;
    VirtualProtect(&vt[slot], sizeof(void*), old, &old);
    return prev;
}

// Point one IAT entry of `module` at `fn`; returns the previous target.
static void* patch_iat(HMODULE module, const char* dll, const char* func, void* fn)
{
    BYTE* base = (BYTE*)module;
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return nullptr;
    for (IMAGE_IMPORT_DESCRIPTOR* d = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); d->Name; d++)
    {
        if (_stricmp((char*)(base + d->Name), dll) != 0 || !d->OriginalFirstThunk) continue;
        IMAGE_THUNK_DATA* names = (IMAGE_THUNK_DATA*)(base + d->OriginalFirstThunk);
        IMAGE_THUNK_DATA* iat = (IMAGE_THUNK_DATA*)(base + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, iat++)
        {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            IMAGE_IMPORT_BY_NAME* ibn = (IMAGE_IMPORT_BY_NAME*)(base + names->u1.AddressOfData);
            if (strcmp((char*)ibn->Name, func) != 0) continue;
            DWORD old;
            VirtualProtect(&iat->u1.Function, sizeof(void*), PAGE_READWRITE, &old);
            void* prev = (void*)iat->u1.Function;
            iat->u1.Function = (DWORD_PTR)fn;
            VirtualProtect(&iat->u1.Function, sizeof(void*), old, &old);
            return prev;
        }
    }
    return nullptr;
}

static bool game_focused()
{
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

static const char* key_name(int vk)
{
    static char buf[64];
    UINT sc = MapVirtualKeyA((UINT)vk, MAPVK_VK_TO_VSC);
    switch (vk) {   // extended keys need bit 24 for GetKeyNameText
    case VK_INSERT: case VK_DELETE: case VK_HOME: case VK_END: case VK_PRIOR: case VK_NEXT:
    case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN: case VK_DIVIDE: case VK_NUMLOCK:
        sc |= 0x100; break;
    case VK_XBUTTON1: return "Mouse 4";
    case VK_XBUTTON2: return "Mouse 5";
    case VK_MBUTTON: return "Middle mouse";
    }
    if (!GetKeyNameTextA((LONG)(sc << 16), buf, sizeof buf)) sprintf(buf, "0x%02X", vk);
    return buf;
}

// ---------------------------------------------------------------------------------------
// Input

static LRESULT CALLBACK hook_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (g_menu_open && imgui_ready)
    {
        bool key_msg = (msg >= WM_KEYFIRST && msg <= WM_KEYLAST);
        bool mouse_msg = (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST);
        if (key_msg || (mouse_msg && !di_mouse))
        {
            ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp);
            return 0;   // the menu owns input while open
        }
    }
    return CallWindowProcA(real_wndproc, hwnd, msg, wp, lp);
}

static void feed_mouse_delta(int dx, int dy, int dz)
{
    ImGuiIO& io = ImGui::GetIO();
    mouse_x = ImClamp(mouse_x + (float)dx, 0.0f, io.DisplaySize.x - 1.0f);
    mouse_y = ImClamp(mouse_y + (float)dy, 0.0f, io.DisplaySize.y - 1.0f);
    mouse_wheel += (float)dz / (float)WHEEL_DELTA;
}

static HRESULT STDMETHODCALLTYPE hook_getstate(void* self, DWORD size, LPVOID data)
{
    HRESULT hr = real_getstate(self, size, data);
    if (!g_menu_open || FAILED(hr) || !data) return hr;
    if (self == di_mouse && size >= sizeof(DIMOUSESTATE) && imgui_ready)
    {
        DIMOUSESTATE* m = (DIMOUSESTATE*)data;
        feed_mouse_delta(m->lX, m->lY, m->lZ);
        for (int i = 0; i < 3; i++) mouse_btn[i] = (m->rgbButtons[i] & 0x80) != 0;
    }
    if (self == di_mouse || self == di_keyboard) memset(data, 0, size);
    return hr;
}

static HRESULT STDMETHODCALLTYPE hook_getdata(void* self, DWORD objsize, LPDIDEVICEOBJECTDATA od,
                                              LPDWORD count, DWORD flags)
{
    HRESULT hr = real_getdata(self, objsize, od, count, flags);
    if (!g_menu_open || FAILED(hr) || !count) return hr;
    if (self == di_mouse && od && imgui_ready)
    {
        for (DWORD i = 0; i < *count; i++)
        {
            const DIDEVICEOBJECTDATA* e = (const DIDEVICEOBJECTDATA*)((BYTE*)od + i * objsize);
            switch (e->dwOfs) {
            case DIMOFS_X: feed_mouse_delta((int)e->dwData, 0, 0); break;
            case DIMOFS_Y: feed_mouse_delta(0, (int)e->dwData, 0); break;
            case DIMOFS_Z: feed_mouse_delta(0, 0, (int)e->dwData); break;
            case DIMOFS_BUTTON0: case DIMOFS_BUTTON1: case DIMOFS_BUTTON2:
                mouse_btn[e->dwOfs - DIMOFS_BUTTON0] = (e->dwData & 0x80) != 0; break;
            }
        }
    }
    if ((self == di_mouse || self == di_keyboard) && !(flags & DIGDD_PEEK)) *count = 0;
    return hr;
}

static HRESULT STDMETHODCALLTYPE hook_di_createdevice(void* di, REFGUID guid, void** dev, LPUNKNOWN outer)
{
    HRESULT hr = real_di_createdevice(di, guid, dev, outer);
    if (FAILED(hr) || !dev || !*dev) return hr;
    bool mouse = IsEqualGUID(guid, GUID_SysMouse) != 0;
    bool kbd = IsEqualGUID(guid, GUID_SysKeyboard) != 0;
    if (!mouse && !kbd) return hr;
    if (mouse) di_mouse = *dev; else di_keyboard = *dev;
    if (void* p = swap_vtable_slot(*dev, DID8_GETDEVICESTATE, (void*)hook_getstate)) real_getstate = (GetDeviceStateFn)p;
    if (void* p = swap_vtable_slot(*dev, DID8_GETDEVICEDATA, (void*)hook_getdata)) real_getdata = (GetDeviceDataFn)p;
    logmsg("ui: hooked DirectInput %s\n", mouse ? "mouse" : "keyboard");
    return hr;
}

extern "C" void ui_on_dinput_created(void* dinput8)
{
    if (void* p = swap_vtable_slot(dinput8, DI8_CREATEDEVICE, (void*)hook_di_createdevice))
        real_di_createdevice = (DICreateDeviceFn)p;
}

// ---------------------------------------------------------------------------------------
// The window

static int* rebinding;      // key setting being rebound, or null
static bool rebind_armed;   // all keys released since the rebind started

static void poll_rebind()
{
    if (!rebinding) return;
    bool any = false;
    for (int vk = 3; vk < 256; vk++)
    {
        if (vk == VK_LBUTTON || vk == VK_RBUTTON) continue;
        if (!(GetAsyncKeyState(vk) & 0x8000)) continue;
        any = true;
        if (!rebind_armed) break;
        if (vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU) continue;   // wait for L/R variant
        if (vk != VK_ESCAPE) *rebinding = vk;
        rebinding = nullptr;
        return;
    }
    if (!any) rebind_armed = true;
}

static void key_button(const char* label, int* vk)
{
    ImGui::PushID(label);
    ImGui::TextUnformatted(label);
    ImGui::SameLine(ImGui::GetFontSize() * 9);
    char text[96];
    if (rebinding == vk) snprintf(text, sizeof text, "press a key (Esc cancels)");
    else snprintf(text, sizeof text, "%s", key_name(*vk));
    if (ImGui::Button(text, ImVec2(ImGui::GetFontSize() * 12, 0)))
    {
        rebinding = vk;
        rebind_armed = false;
    }
    ImGui::PopID();
}

static void help(const char* text)
{
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::BeginItemTooltip())
    {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

static void draw_window()
{
    Config& c = g_cfg;
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 30, 0), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(40, 40), ImGuiCond_FirstUseEver);
    bool open = true;
    if (!ImGui::Begin("Freedom Fighters high FPS fix", &open, ImGuiWindowFlags_NoCollapse))
    {
        ImGui::End();
        return;
    }

    if (ImGui::CollapsingHeader("Frame rate", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::SliderFloat("FPS limit", &c.fps_limit, 0.0f, 360.0f, c.fps_limit < 10.0f ? "uncapped" : "%.1f");
        const float presets[] = { 60.0f, 144.0f, 204.8f, 240.0f, 256.0f };
        for (float p : presets)
        {
            char b[16]; snprintf(b, sizeof b, "%g", p);
            if (ImGui::SmallButton(b)) c.fps_limit = p;
            ImGui::SameLine();
        }
        ImGui::NewLine();
        help("204.8 and 256 give perfectly even frame times (the game counts time in 1/1024 s).");
        bool fix = c.fix_hero != 0;
        if (ImGui::Checkbox("Fix hero walk/run at high fps", &fix)) c.fix_hero = fix;
        bool rehit = c.fix_bullet_rehit != 0;
        if (ImGui::Checkbox("Fix bullets hitting a body twice", &rehit)) c.fix_bullet_rehit = rehit;
        help("At high fps a bullet could count a second full hit on the same body. Applies to enemies' bullets too.");
        bool refire = c.fix_refire != 0;
        if (ImGui::Checkbox("Fix weapon refire timing", &refire)) c.fix_refire = refire;
        help("Keeps every weapon's fire rate identical to 60 fps at any frame rate.");
        bool qpc = c.use_qpc != 0;
        if (ImGui::Checkbox("Precise game clock (restart)", &qpc)) c.use_qpc = qpc;
        bool lg = c.log != 0;
        if (ImGui::Checkbox("Write ffhfr.log (restart)", &lg)) c.log = lg;
    }

    if (ImGui::CollapsingHeader("Menu"))
    {
        key_button("Menu key", &c.menu_key);
        ImGui::SliderFloat("Menu scale", &c.ui_scale, 0.75f, 3.0f, "%.2f");
    }

    ImGui::Separator();
    if (ImGui::Button("Save")) cfg_save();
    help("Writes ffhfr.ini in the game folder.");
    ImGui::SameLine();
    if (ImGui::Button("Reset all to defaults")) cfg_defaults(&c);
    ImGui::SameLine();
    if (ImGui::Button("Close")) open = false;
    ImGui::End();
    if (!open) g_menu_open = 0;
}

static bool init_imgui(IDirect3DDevice8* dev)
{
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    static char ini[MAX_PATH];
    snprintf(ini, sizeof ini, "%sffhfr_imgui.ini", g_game_dir);
    io.IniFilename = ini;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    ImGui::StyleColorsDark();
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = 6.0f;
    s.FrameRounding = 4.0f;
    base_style = s;
    if (!ImGui_ImplWin32_Init(game_hwnd) || !ImGui_ImplDX8_Init(dev))
    {
        logmsg("ui: ImGui backend init failed\n");
        return false;
    }
    logmsg("ui: ImGui ready\n");
    return true;
}

static void apply_scale()
{
    if (applied_scale == g_cfg.ui_scale) return;
    float sc = ImClamp(g_cfg.ui_scale, 0.5f, 4.0f);
    ImGuiStyle& s = ImGui::GetStyle();
    s = base_style;
    s.ScaleAllSizes(sc);
    s.FontScaleMain = sc;
    applied_scale = g_cfg.ui_scale;
}

static void poll_menu_key()
{
    static bool down = true;
    bool now = game_focused() && (GetAsyncKeyState(g_cfg.menu_key) & 0x8000) && !rebinding;
    if (now && !down)
    {
        g_menu_open = !g_menu_open;
        if (g_menu_open && imgui_ready)
        {
            ImGuiIO& io = ImGui::GetIO();
            mouse_x = io.DisplaySize.x * 0.5f;
            mouse_y = io.DisplaySize.y * 0.5f;
            mouse_wheel = 0.0f;
            mouse_btn[0] = mouse_btn[1] = mouse_btn[2] = false;
        }
    }
    down = now;
}

static HRESULT STDMETHODCALLTYPE hook_present(IDirect3DDevice8* dev, const RECT* src, const RECT* dst,
                                              HWND wnd, const RGNDATA* dirty)
{
    static IDirect3DDevice8* logged;
    if (dev != logged) { logged = dev; logmsg("ui: Present on device %p (tracked %p)\n", dev, ui_device); }
    poll_menu_key();
    if (g_menu_open && dev == ui_device)
    {
        if (!imgui_ready) imgui_ready = init_imgui(dev);
        if (imgui_ready)
        {
            poll_rebind();
            apply_scale();
            ImGui_ImplDX8_NewFrame();
            ImGui_ImplWin32_NewFrame();
            ImGuiIO& io = ImGui::GetIO();
            io.MouseDrawCursor = true;
            if (di_mouse)
            {
                io.AddMousePosEvent(mouse_x, mouse_y);
                for (int i = 0; i < 3; i++) io.AddMouseButtonEvent(i, mouse_btn[i]);
                if (mouse_wheel != 0.0f) io.AddMouseWheelEvent(0.0f, mouse_wheel);
                mouse_wheel = 0.0f;
            }
            ImGui::NewFrame();
            draw_window();
            ImGui::EndFrame();
            ImGui::Render();
            if (SUCCEEDED(dev->BeginScene()))
            {
                ImGui_ImplDX8_RenderDrawData(ImGui::GetDrawData());
                dev->EndScene();
            }
        }
    }
    return real_present(dev, src, dst, wnd, dirty);
}

static HRESULT STDMETHODCALLTYPE hook_reset(IDirect3DDevice8* dev, D3DPRESENT_PARAMETERS* pp)
{
    if (imgui_ready) ImGui_ImplDX8_InvalidateDeviceObjects();
    return real_reset(dev, pp);
}

static HRESULT STDMETHODCALLTYPE hook_createdevice(IDirect3D8* d3d, UINT adapter, D3DDEVTYPE type, HWND focus,
                                                   DWORD flags, D3DPRESENT_PARAMETERS* pp, IDirect3DDevice8** out)
{
    HRESULT hr = real_createdevice(d3d, adapter, type, focus, flags, pp, out);
    if (FAILED(hr) || !out || !*out) return hr;
    // The game may create more than one device (e.g. at startup); always follow the newest.
    // All devices share one vtable, so the hooks are only installed once.
    if (imgui_ready)
    {
        ImGui_ImplDX8_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        imgui_ready = false;
    }
    ui_device = *out;
    HWND wnd = (pp && pp->hDeviceWindow) ? pp->hDeviceWindow : focus;
    if (void* p = swap_vtable_slot(ui_device, DEV8_PRESENT, (void*)hook_present)) real_present = (PresentFn)p;
    if (void* p = swap_vtable_slot(ui_device, DEV8_RESET, (void*)hook_reset)) real_reset = (ResetFn)p;
    if (wnd && wnd != game_hwnd)
    {
        if (game_hwnd && real_wndproc) SetWindowLongPtrA(game_hwnd, GWLP_WNDPROC, (LONG_PTR)real_wndproc);
        game_hwnd = wnd;
        real_wndproc = (WNDPROC)SetWindowLongPtrA(game_hwnd, GWLP_WNDPROC, (LONG_PTR)hook_wndproc);
    }
    logmsg("ui: hooked D3D8 device %p, window %p, menu key %s\n", ui_device, game_hwnd, key_name(g_cfg.menu_key));
    return hr;
}

static IDirect3D8* WINAPI hook_d3dcreate(UINT sdk)
{
    IDirect3D8* d3d = real_d3dcreate(sdk);
    if (d3d)
        if (void* p = swap_vtable_slot(d3d, D3D8_CREATEDEVICE, (void*)hook_createdevice))
            real_createdevice = (CreateDeviceFn)p;
    return d3d;
}

extern "C" void ui_install(void)
{
    void* prev = patch_iat(GetModuleHandleA(nullptr), "d3d8.dll", "Direct3DCreate8", (void*)hook_d3dcreate);
    if (!prev)
    {
        logmsg("ui: Direct3DCreate8 import not found, settings window disabled\n");
        return;
    }
    real_d3dcreate = (Direct3DCreate8Fn)prev;
    logmsg("ui: installed\n");
}
