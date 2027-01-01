// Drives d3d9.dll like the game does: full screen 640x480, Reset to another mode, and a second
// device on top. Fails if the Windows display mode changes or the window does not cover the desktop.
#include <windows.h>
#include <d3d9.h>
#include <cstdio>

static int failures = 0;
static void check(bool ok, const char* what) {
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

static SIZE desktop() {
    DEVMODEA dm{};
    dm.dmSize = sizeof dm;
    EnumDisplaySettingsA(nullptr, ENUM_CURRENT_SETTINGS, &dm);
    return {static_cast<LONG>(dm.dmPelsWidth), static_cast<LONG>(dm.dmPelsHeight)};
}

static bool covers(HWND wnd, SIZE s) {
    // Not GetWindowRect: the DLL redirects it to report the size the program asked for.
    WINDOWINFO info{};
    info.cbSize = sizeof info;
    GetWindowInfo(wnd, &info);
    const RECT r = info.rcWindow;
    return r.left == 0 && r.top == 0 && r.right == s.cx && r.bottom == s.cy;
}

static D3DPRESENT_PARAMETERS fullScreen(HWND wnd, UINT w, UINT h, D3DFORMAT format) {
    D3DPRESENT_PARAMETERS pp{};
    pp.BackBufferWidth = w;
    pp.BackBufferHeight = h;
    pp.BackBufferFormat = format;
    pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = wnd;
    pp.Flags = D3DPRESENTFLAG_LOCKABLE_BACKBUFFER;
    return pp;
}

// Left half red, right half blue; returns false if the screen does not show it stretched.
static bool drawAndVerify(IDirect3DDevice9* dev, LONG w, LONG h, SIZE desk) {
    const D3DRECT left{0, 0, w / 2, h}, right{w / 2, 0, w, h};
    for (int i = 0; i < 20; ++i) {
        dev->Clear(1, &left, D3DCLEAR_TARGET, 0xFFFF0000, 1, 0);
        dev->Clear(1, &right, D3DCLEAR_TARGET, 0xFF0000FF, 1, 0);
        if (FAILED(dev->Present(nullptr, nullptr, nullptr, nullptr))) return false;
        MSG m;
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
        Sleep(15);
    }
    HDC dc = GetDC(nullptr);
    const COLORREF a = GetPixel(dc, desk.cx / 4, desk.cy / 2), b = GetPixel(dc, desk.cx * 3 / 4, desk.cy / 2);
    ReleaseDC(nullptr, dc);
    printf("      pixels %06lX %06lX\n", a, b);
    return GetRValue(a) > 200 && GetBValue(a) < 50 && GetBValue(b) > 200 && GetRValue(b) < 50;
}

int main() {
    SetProcessDPIAware();
    WNDCLASSA wc{};
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "Requiem";
    RegisterClassA(&wc);
    HWND wnd = CreateWindowExA(WS_EX_TOPMOST, "Requiem", "host", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480,
                               nullptr, nullptr, wc.hInstance, nullptr);
    const SIZE desk = desktop();

    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    check(d3d != nullptr, "Direct3DCreate9");
    if (!d3d) return 1;

    IDirect3DDevice9* dev = nullptr;
    D3DPRESENT_PARAMETERS pp = fullScreen(wnd, 640, 480, D3DFMT_X8R8G8B8);
    check(SUCCEEDED(d3d->CreateDevice(0, D3DDEVTYPE_HAL, wnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev)),
          "640x480 full screen device");
    if (!dev) return 1;
    check(!pp.Windowed, "caller still sees full screen");
    SIZE now = desktop();
    check(now.cx == desk.cx && now.cy == desk.cy, "display mode unchanged after CreateDevice");
    check(covers(wnd, desk), "window covers the desktop");
    D3DDISPLAYMODE mode{};
    dev->GetDisplayMode(0, &mode);
    check(mode.Width == 640 && mode.Height == 480, "device reports 640x480");
    check(drawAndVerify(dev, 640, 480, desk), "picture fills the screen");

    pp = fullScreen(wnd, 800, 600, D3DFMT_R5G6B5);
    check(SUCCEEDED(dev->Reset(&pp)), "Reset to 800x600 16-bit");
    now = desktop();
    check(now.cx == desk.cx && now.cy == desk.cy, "display mode unchanged after Reset");
    check(drawAndVerify(dev, 800, 600, desk), "picture fills the screen after Reset");

    // The game keeps DirectDraw alive while Glide opens its own device.
    IDirect3DDevice9* second = nullptr;
    pp = fullScreen(wnd, static_cast<UINT>(desk.cx), static_cast<UINT>(desk.cy), D3DFMT_X8R8G8B8);
    check(SUCCEEDED(d3d->CreateDevice(0, D3DDEVTYPE_HAL, wnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &second)),
          "second device at desktop resolution");
    if (second) {
        check(drawAndVerify(second, desk.cx, desk.cy, desk), "second device draws");
        second->Release();
    }
    check(dev->TestCooperativeLevel() == D3D_OK, "first device was not lost");
    check(drawAndVerify(dev, 800, 600, desk), "first device draws again");
    dev->Release();
    d3d->Release();
    printf("%d failure(s)\n", failures);
    return failures;
}
