// Keeps the game in a borderless window instead of exclusive full screen.
//
// The game switches between two renderers that each want their own display mode:
// DirectDraw (movies and menus, 640x480) and Glide/Direct3D (the 3D world). Both end up
// in Direct3D 9, so every full screen device is created windowed here, over a window that
// covers the desktop. Windows scales the picture and never changes the display mode.
#include "video.h"

#include <d3d9.h>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <map>

#ifdef _MSC_VER
#include <intrin.h>
#define RETURN_ADDRESS() _ReturnAddress()
#else
#define RETURN_ADDRESS() __builtin_return_address(0)
#endif

namespace {

// --- Settings and log ---

bool gEnabled = true;
bool gKeepAspect = false;
wchar_t gLogPath[MAX_PATH + 32];

void logLine(const char* fmt, ...) {
    FILE* f = _wfopen(gLogPath, L"a");
    if (!f) return;
    static const DWORD start = GetTickCount();
    fprintf(f, "%7.2f  ", (GetTickCount() - start) / 1000.0);
    va_list args;
    va_start(args, fmt);
    vfprintf(f, fmt, args);
    va_end(args);
    fputc('\n', f);
    fclose(f);
}

// --- State ---

struct Screen {
    HWND window = nullptr;
    int width = 0, height = 0; // resolution the game believes the display has
    UINT refresh = 0;
    D3DFORMAT format = D3DFMT_UNKNOWN;
    bool bars = false; // picture is centered with black bars instead of stretched
    bool corner = false; // picture is only the top left corner of a bigger back buffer
};

struct DeviceCalls {
    HRESULT(WINAPI* getDisplayMode)(IDirect3DDevice9*, UINT, D3DDISPLAYMODE*);
    HRESULT(WINAPI* reset)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
    HRESULT(WINAPI* present)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
};

using CreateDeviceFn = HRESULT(WINAPI*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD,
                                        D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);

CRITICAL_SECTION gLock; // protects the maps and gActive
std::map<void**, CreateDeviceFn> gCreateDevice; // originals, by vtable
std::map<void**, DeviceCalls> gDeviceCalls;     // originals, by vtable
std::map<IDirect3DDevice9*, Screen> gScreens;
Screen gActive; // screen of the device that drew last
Screen gMenu;   // last full screen mode set through DirectDraw

struct Lock {
    Lock() { EnterCriticalSection(&gLock); }
    ~Lock() { LeaveCriticalSection(&gLock); }
};

void** vtable(void* object) { return *static_cast<void***>(object); }

template <class Fn>
Fn replaceSlot(void** slot, Fn hook) {
    void* old = *slot;
    DWORD protect;
    if (VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &protect)) {
        *slot = reinterpret_cast<void*>(hook);
        VirtualProtect(slot, sizeof *slot, protect, &protect);
    }
    return reinterpret_cast<Fn>(old);
}

Screen screenOf(IDirect3DDevice9* dev) {
    Lock lock;
    auto it = gScreens.find(dev);
    return it == gScreens.end() ? Screen{} : it->second;
}

Screen activeScreen() {
    Lock lock;
    return gActive;
}

// --- Window ---

// Exclusive full screen always used the primary monitor, whose origin is (0,0).
RECT monitorRect() {
    return {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
}

void coverMonitor(HWND wnd) {
    const LONG style = GetWindowLongA(wnd, GWL_STYLE);
    if (style & WS_CHILD) return;
    const LONG wanted = (style & ~WS_OVERLAPPEDWINDOW) | WS_POPUP;
    const RECT m = monitorRect();
    RECT r{};
    GetWindowRect(wnd, &r);
    if (style == wanted && EqualRect(&r, &m)) return;
    if (style != wanted) SetWindowLongA(wnd, GWL_STYLE, wanted);
    SetWindowPos(wnd, nullptr, 0, 0, m.right, m.bottom,
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

// Largest rectangle with the game's proportions, centered on the monitor.
RECT centered(const Screen& s) {
    const RECT m = monitorRect();
    int w = m.right, h = MulDiv(w, s.height, s.width);
    if (h > m.bottom) { h = m.bottom; w = MulDiv(h, s.width, s.height); }
    const int x = (m.right - w) / 2, y = (m.bottom - h) / 2;
    return {x, y, x + w, y + h};
}

void paintBars(const Screen& s) {
    HDC dc = GetDC(s.window);
    if (!dc) return;
    const RECT pic = centered(s);
    ExcludeClipRect(dc, pic.left, pic.top, pic.right, pic.bottom);
    const RECT m = monitorRect();
    FillRect(dc, &m, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    ReleaseDC(s.window, dc);
}

// --- Cursor ---
// The menus use the Windows cursor and expect it in the game's resolution (640x480), while the
// real one moves over the whole picture. Positions are converted in both directions.

RECT pictureRect(const Screen& s) { return s.bars ? centered(s) : monitorRect(); }

POINT toGame(const Screen& s, POINT p) {
    const RECT r = pictureRect(s);
    const LONG x = (p.x - r.left) * s.width / (r.right - r.left);
    const LONG y = (p.y - r.top) * s.height / (r.bottom - r.top);
    return {std::clamp<LONG>(x, 0, s.width - 1), std::clamp<LONG>(y, 0, s.height - 1)};
}

RECT toScreen(const Screen& s, const RECT& g) {
    const RECT r = pictureRect(s);
    const LONG w = r.right - r.left, h = r.bottom - r.top;
    return {r.left + g.left * w / s.width, r.top + g.top * h / s.height,
            r.left + g.right * w / s.width, r.top + g.bottom * h / s.height};
}

// Like real full screen: the cursor cannot leave for another monitor while the game is in front.
void keepCursorInside(const Screen& s) {
    if (GetForegroundWindow() != s.window) return; // never hold the cursor after Alt+Tab
    RECT clip, both;
    const RECT area = pictureRect(s);
    if (!GetClipCursor(&clip)) return;
    if (IntersectRect(&both, &clip, &area) && EqualRect(&both, &clip)) return;
    ClipCursor(&area);
}
// --- Direct3D 9 ---

HWND targetWindow(const D3DPRESENT_PARAMETERS& pp, HWND focus) {
    return pp.hDeviceWindow ? pp.hDeviceWindow : focus;
}

// Converts full screen parameters to windowed and describes the screen the game asked for.
Screen makeWindowed(D3DPRESENT_PARAMETERS& pp, HWND wnd) {
    Screen s;
    s.window = wnd;
    s.width = static_cast<int>(pp.BackBufferWidth);
    s.height = static_cast<int>(pp.BackBufferHeight);
    s.refresh = pp.FullScreen_RefreshRateInHz ? pp.FullScreen_RefreshRateInHz : 60;
    s.format = pp.BackBufferFormat == D3DFMT_A8R8G8B8 ? D3DFMT_X8R8G8B8 : pp.BackBufferFormat;

    pp.Windowed = TRUE;
    pp.hDeviceWindow = wnd;
    pp.FullScreen_RefreshRateInHz = 0;
    if (pp.PresentationInterval != D3DPRESENT_INTERVAL_IMMEDIATE &&
        pp.PresentationInterval != D3DPRESENT_INTERVAL_DEFAULT)
        pp.PresentationInterval = D3DPRESENT_INTERVAL_ONE; // the others need full screen

    const RECT m = monitorRect();
    const RECT pic = gKeepAspect ? centered(s) : m;
    // Drawing to only part of the window requires the COPY swap effect.
    if (!EqualRect(&pic, &m) && pp.BackBufferCount <= 1 && pp.MultiSampleType == D3DMULTISAMPLE_NONE) {
        pp.SwapEffect = D3DSWAPEFFECT_COPY;
        s.bars = true;
    }
    return s;
}

// ddraw.dll swaps between full screen and window every time Glide opens or closes. Leaving the
// game during play inverts that order, and the 640x480 menu is then drawn in the corner of a
// window device with the size of the desktop. Only that corner is shown, enlarged.
Screen makeCorner(D3DPRESENT_PARAMETERS& pp, HWND wnd) {
    Screen s;
    {
        Lock lock;
        s = gMenu;
    }
    if (!s.window || s.window != wnd || pp.BackBufferCount > 1 ||
        pp.MultiSampleType != D3DMULTISAMPLE_NONE || static_cast<int>(pp.BackBufferWidth) <= s.width ||
        static_cast<int>(pp.BackBufferHeight) <= s.height)
        return Screen{};
    pp.SwapEffect = D3DSWAPEFFECT_COPY; // required to present part of the back buffer
    const RECT pic = centered(s), m = monitorRect();
    s.bars = gKeepAspect && !EqualRect(&pic, &m);
    s.corner = true;
    return s;
}

bool calledFromDirectDraw(void* returnAddress) {
    HMODULE caller = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       static_cast<LPCSTR>(returnAddress), &caller);
    return caller && caller == GetModuleHandleA("ddraw.dll");
}

// Hands the values filled in by Direct3D back to the caller, still as full screen.
void copyBack(D3DPRESENT_PARAMETERS& out, const D3DPRESENT_PARAMETERS& used) {
    out.BackBufferWidth = used.BackBufferWidth;
    out.BackBufferHeight = used.BackBufferHeight;
    out.BackBufferFormat = used.BackBufferFormat;
    out.BackBufferCount = used.BackBufferCount;
}

void activate(IDirect3DDevice9* dev, const Screen& s) {
    {
        Lock lock;
        gScreens[dev] = s;
        gActive = s;
    }
    if (!s.window) return;
    coverMonitor(s.window);
    if (s.bars) paintBars(s);
    keepCursorInside(s);
}

void rememberMenu(const Screen& s) {
    Lock lock;
    gMenu = s;
}

DeviceCalls callsOf(IDirect3DDevice9* dev) {
    Lock lock;
    return gDeviceCalls[vtable(dev)];
}

HRESULT WINAPI hookGetDisplayMode(IDirect3DDevice9* dev, UINT chain, D3DDISPLAYMODE* mode) {
    const HRESULT hr = callsOf(dev).getDisplayMode(dev, chain, mode);
    const Screen s = screenOf(dev);
    if (SUCCEEDED(hr) && mode && s.window && !s.corner)
        *mode = {static_cast<UINT>(s.width), static_cast<UINT>(s.height), s.refresh, s.format};
    return hr;
}

HRESULT WINAPI hookReset(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp) {
    const DeviceCalls calls = callsOf(dev);
    if (!pp) return calls.reset(dev, pp);
    const bool directDraw = calledFromDirectDraw(RETURN_ADDRESS());
    HWND focus = nullptr;
    D3DDEVICE_CREATION_PARAMETERS cp;
    if (SUCCEEDED(dev->GetCreationParameters(&cp))) focus = cp.hFocusWindow;

    D3DPRESENT_PARAMETERS mine = *pp;
    if (pp->Windowed) {
        const Screen s = directDraw ? makeCorner(mine, targetWindow(*pp, focus)) : Screen{};
        const HRESULT hr = calls.reset(dev, &mine);
        logLine("Window reset %ux%u corner %d: 0x%08lX", mine.BackBufferWidth, mine.BackBufferHeight,
                s.corner, static_cast<unsigned long>(hr));
        if (SUCCEEDED(hr)) {
            copyBack(*pp, mine);
            activate(dev, s);
        }
        return hr;
    }
    const Screen s = makeWindowed(mine, targetWindow(*pp, focus));
    const HRESULT hr = calls.reset(dev, &mine);
    logLine("Reset %dx%d -> borderless window: 0x%08lX", s.width, s.height, static_cast<unsigned long>(hr));
    if (SUCCEEDED(hr)) {
        copyBack(*pp, mine);
        activate(dev, s);
        if (directDraw) rememberMenu(s);
    }
    return hr;
}

HRESULT WINAPI hookPresent(IDirect3DDevice9* dev, const RECT* src, const RECT* dst, HWND wnd,
                           const RGNDATA* dirty) {
    const DeviceCalls calls = callsOf(dev);
    const Screen s = screenOf(dev);
    if (!s.window) return calls.present(dev, src, dst, wnd, dirty);
    {
        Lock lock;
        gActive = s;
    }
    if (IsIconic(s.window)) return calls.present(dev, src, dst, wnd, dirty);
    coverMonitor(s.window);
    keepCursorInside(s);
    if (!s.bars && !s.corner) return calls.present(dev, src, dst, wnd, dirty);
    if (s.bars) paintBars(s);
    const RECT pic = pictureRect(s), corner{0, 0, s.width, s.height};
    return calls.present(dev, s.corner ? &corner : src, &pic, wnd, nullptr);
}

void hookDevice(IDirect3DDevice9* dev) {
    Lock lock;
    void** vt = vtable(dev);
    if (gDeviceCalls.count(vt)) return;
    DeviceCalls& c = gDeviceCalls[vt];
    // Slot numbers are fixed by the COM interface in d3d9.h.
    c.getDisplayMode = replaceSlot(&vt[8], hookGetDisplayMode);
    c.reset = replaceSlot(&vt[16], hookReset);
    c.present = replaceSlot(&vt[17], hookPresent);
}

HRESULT WINAPI hookCreateDevice(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, HWND focus,
                                DWORD flags, D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** out) {
    CreateDeviceFn create;
    {
        Lock lock;
        create = gCreateDevice[vtable(d3d)];
    }
    if (!pp || !out) return create(d3d, adapter, type, focus, flags, pp, out);
    const bool directDraw = calledFromDirectDraw(RETURN_ADDRESS());

    Screen s;
    HRESULT hr;
    if (pp->Windowed) {
        D3DPRESENT_PARAMETERS mine = *pp;
        if (directDraw) s = makeCorner(mine, targetWindow(*pp, focus));
        hr = create(d3d, adapter, type, focus, flags, &mine, out);
        logLine("Window device %ux%u corner %d: 0x%08lX", mine.BackBufferWidth, mine.BackBufferHeight,
                s.corner, static_cast<unsigned long>(hr));
        if (SUCCEEDED(hr)) copyBack(*pp, mine);
    } else {
        D3DPRESENT_PARAMETERS mine = *pp;
        s = makeWindowed(mine, targetWindow(*pp, focus));
        hr = create(d3d, adapter, type, focus, flags, &mine, out);
        logLine("Full screen %dx%d format %d buffers %u swap %d -> borderless window: 0x%08lX",
                s.width, s.height, static_cast<int>(pp->BackBufferFormat), pp->BackBufferCount,
                static_cast<int>(pp->SwapEffect), static_cast<unsigned long>(hr));
        if (FAILED(hr)) { // better a flickering game than no game
            hr = create(d3d, adapter, type, focus, flags, pp, out);
            logLine("Falling back to real full screen: 0x%08lX", static_cast<unsigned long>(hr));
            s = Screen{};
        } else {
            copyBack(*pp, mine);
        }
    }
    if (FAILED(hr)) return hr;
    hookDevice(*out);
    activate(*out, s);
    if (directDraw && s.window && !s.corner) rememberMenu(s);
    return hr;
}

// --- Windows functions called by the game and by its DirectDraw and Glide wrappers ---

// A captionless top-level window of the game, i.e. one meant to fill the screen.
bool isFullScreenWindow(HWND wnd) {
    char name[32];
    if (!GetClassNameA(wnd, name, sizeof name)) return false;
    if (strcmp(name, "Requiem") != 0 && strcmp(name, "nGlideWnd") != 0) return false;
    const LONG style = GetWindowLongA(wnd, GWL_STYLE);
    return !(style & WS_CHILD) && (style & WS_CAPTION) != WS_CAPTION;
}

BOOL WINAPI hookSetWindowPos(HWND wnd, HWND after, int x, int y, int w, int h, UINT flags) {
    if (!(flags & SWP_NOSIZE) && isFullScreenWindow(wnd)) {
        const RECT m = monitorRect();
        x = y = 0;
        w = m.right;
        h = m.bottom;
    }
    return SetWindowPos(wnd, after, x, y, w, h, flags);
}

BOOL WINAPI hookMoveWindow(HWND wnd, int x, int y, int w, int h, BOOL repaint) {
    if (isFullScreenWindow(wnd)) {
        const RECT m = monitorRect();
        x = y = 0;
        w = m.right;
        h = m.bottom;
    }
    return MoveWindow(wnd, x, y, w, h, repaint);
}

BOOL WINAPI hookClipCursor(const RECT* rect) {
    const Screen s = activeScreen();
    if (!s.window || GetForegroundWindow() != s.window) return ClipCursor(rect);
    const RECT whole{0, 0, s.width, s.height};
    RECT r;
    if (!rect || !IntersectRect(&r, rect, &whole)) r = whole;
    r = toScreen(s, r);
    return ClipCursor(&r);
}

BOOL WINAPI hookGetCursorPos(POINT* p) {
    const BOOL ok = GetCursorPos(p);
    const Screen s = activeScreen();
    if (ok && s.window) *p = toGame(s, *p);
    return ok;
}

BOOL WINAPI hookSetCursorPos(int x, int y) {
    const Screen s = activeScreen();
    if (!s.window) return SetCursorPos(x, y);
    // Middle of the enlarged pixel, so that reading it back gives the same position.
    const RECT r = toScreen(s, {x, y, x + 1, y + 1});
    return SetCursorPos((r.left + r.right) / 2, (r.top + r.bottom) / 2);
}

void convertMouse(MSG* m) {
    const Screen s = activeScreen();
    if (!s.window || m->hwnd != s.window) return;
    m->pt = toGame(s, m->pt);
    if (m->message < WM_MOUSEFIRST || m->message > WM_MOUSELAST) return;
    // The window starts at (0,0), so client and screen positions are the same.
    const POINT p = toGame(s, {static_cast<short>(LOWORD(m->lParam)), static_cast<short>(HIWORD(m->lParam))});
    m->lParam = MAKELPARAM(p.x, p.y);
}

BOOL WINAPI hookPeekMessage(MSG* m, HWND wnd, UINT first, UINT last, UINT remove) {
    const BOOL got = PeekMessageA(m, wnd, first, last, remove);
    if (got) convertMouse(m);
    return got;
}

BOOL WINAPI hookGetMessage(MSG* m, HWND wnd, UINT first, UINT last) {
    const BOOL got = GetMessageA(m, wnd, first, last);
    if (got > 0) convertMouse(m);
    return got;
}
// The window covers the monitor, but the game must see it with the size it asked for.
BOOL WINAPI hookGetWindowRect(HWND wnd, RECT* rect) {
    const Screen s = activeScreen();
    if (rect && s.window && (wnd == s.window || wnd == GetDesktopWindow())) {
        *rect = {0, 0, s.width, s.height};
        return TRUE;
    }
    return GetWindowRect(wnd, rect);
}

BOOL WINAPI hookGetClientRect(HWND wnd, RECT* rect) {
    const Screen s = activeScreen();
    if (rect && s.window && wnd == s.window) {
        *rect = {0, 0, s.width, s.height};
        return TRUE;
    }
    return GetClientRect(wnd, rect);
}

LONG WINAPI hookChangeDisplaySettings(DEVMODEA*, DWORD) { return DISP_CHANGE_SUCCESSFUL; }

// Replaces a function in the import table of one module.
void redirect(HMODULE module, const char* name, void* hook) {
    if (!module) return;
    auto* base = reinterpret_cast<BYTE*>(module);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return;
    for (auto* imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp) {
        if (_stricmp(reinterpret_cast<char*>(base + imp->Name), "user32.dll") || !imp->OriginalFirstThunk) continue;
        auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->OriginalFirstThunk);
        auto* slots = reinterpret_cast<void**>(base + imp->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            auto* by = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
            if (!strcmp(reinterpret_cast<char*>(by->Name), name)) replaceSlot(slots, hook);
        }
    }
}

template <class Fn>
void* address(Fn fn) { return reinterpret_cast<void*>(fn); }

void redirectAll() {
    HMODULE game = GetModuleHandleA(nullptr);
    redirect(game, "GetCursorPos", address(hookGetCursorPos));
    redirect(game, "SetCursorPos", address(hookSetCursorPos));
    redirect(game, "PeekMessageA", address(hookPeekMessage));
    redirect(game, "GetMessageA", address(hookGetMessage));
    redirect(game, "ClipCursor", address(hookClipCursor));
    redirect(game, "GetWindowRect", address(hookGetWindowRect));
    redirect(game, "GetClientRect", address(hookGetClientRect));
    redirect(game, "MoveWindow", address(hookMoveWindow));
    for (const char* dll : {"ddraw.dll", "glide2x.dll"}) {
        redirect(GetModuleHandleA(dll), "SetWindowPos", address(hookSetWindowPos));
        redirect(GetModuleHandleA(dll), "ChangeDisplaySettingsA", address(hookChangeDisplaySettings));
    }
}

} // namespace

void videoInit(HMODULE self) {
    InitializeCriticalSection(&gLock);
    wchar_t ini[MAX_PATH + 32];
    const DWORD n = GetModuleFileNameW(self, ini, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return;
    wchar_t* slash = wcsrchr(ini, L'\\');
    if (!slash) return;
    wcscpy(slash + 1, L"RequiemResolution.log");
    wcscpy(gLogPath, ini);
    wcscpy(slash + 1, L"RequiemResolution.ini");
    gEnabled = GetPrivateProfileIntW(L"Video", L"Borderless", 1, ini) != 0;
    gKeepAspect = GetPrivateProfileIntW(L"Video", L"KeepAspect", 0, ini) != 0;
    DeleteFileW(gLogPath);
    if (!gEnabled) {
        logLine("Disabled in the INI");
        return;
    }
    SetProcessDPIAware(); // real pixels even with Windows scaling above 100%
    redirectAll();
    logLine("Loaded; desktop %dx%d, KeepAspect=%d", GetSystemMetrics(SM_CXSCREEN),
            GetSystemMetrics(SM_CYSCREEN), gKeepAspect);
}

void videoHook(void* d3d9) {
    if (!gEnabled) return;
    Lock lock;
    void** vt = vtable(d3d9);
    if (gCreateDevice.count(vt)) return;
    gCreateDevice[vt] = reinterpret_cast<CreateDeviceFn>(vt[16]);
    replaceSlot(&vt[16], hookCreateDevice);
}
