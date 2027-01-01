// d3d9.dll proxy: forwards each export to the original Windows DLL.
#include <windows.h>
#include <cwchar>

#include "video.h"

namespace {

FARPROC real(const char* name) {
    // Lazy loading: LoadLibrary inside DllMain can deadlock the process.
    static HMODULE dll = [] {
        wchar_t path[MAX_PATH + 16];
        const UINT n = GetSystemDirectoryW(path, MAX_PATH); // SysWOW64 on 64-bit Windows
        if (n == 0 || n >= MAX_PATH) return HMODULE(nullptr);
        wcscat(path, L"\\d3d9.dll");
        return LoadLibraryW(path);
    }();
    return dll ? GetProcAddress(dll, name) : nullptr;
}

template <class Fn>
Fn realAs(const char* name) {
    return reinterpret_cast<Fn>(reinterpret_cast<void*>(real(name)));
}

} // namespace

extern "C" {

void* WINAPI Direct3DCreate9(UINT sdk) {
    auto fn = realAs<void*(WINAPI*)(UINT)>("Direct3DCreate9");
    void* d3d = fn ? fn(sdk) : nullptr;
    if (d3d) videoHook(d3d);
    return d3d;
}

// Not used by the game or its wrappers; forwarded for anything else in the process.
HRESULT WINAPI Direct3DCreate9Ex(UINT sdk, void** out) {
    auto fn = realAs<HRESULT(WINAPI*)(UINT, void**)>("Direct3DCreate9Ex");
    return fn ? fn(sdk, out) : E_FAIL;
}

void* WINAPI Direct3DShaderValidatorCreate9() {
    auto fn = realAs<void*(WINAPI*)()>("Direct3DShaderValidatorCreate9");
    return fn ? fn() : nullptr;
}

int WINAPI D3DPERF_BeginEvent(DWORD color, LPCWSTR name) {
    auto fn = realAs<int(WINAPI*)(DWORD, LPCWSTR)>("D3DPERF_BeginEvent");
    return fn ? fn(color, name) : -1;
}

int WINAPI D3DPERF_EndEvent() {
    auto fn = realAs<int(WINAPI*)()>("D3DPERF_EndEvent");
    return fn ? fn() : -1;
}

DWORD WINAPI D3DPERF_GetStatus() {
    auto fn = realAs<DWORD(WINAPI*)()>("D3DPERF_GetStatus");
    return fn ? fn() : 0;
}

BOOL WINAPI D3DPERF_QueryRepeatFrame() {
    auto fn = realAs<BOOL(WINAPI*)()>("D3DPERF_QueryRepeatFrame");
    return fn ? fn() : FALSE;
}

void WINAPI D3DPERF_SetMarker(DWORD color, LPCWSTR name) {
    if (auto fn = realAs<void(WINAPI*)(DWORD, LPCWSTR)>("D3DPERF_SetMarker")) fn(color, name);
}

void WINAPI D3DPERF_SetOptions(DWORD options) {
    if (auto fn = realAs<void(WINAPI*)(DWORD)>("D3DPERF_SetOptions")) fn(options);
}

void WINAPI D3DPERF_SetRegion(DWORD color, LPCWSTR name) {
    if (auto fn = realAs<void(WINAPI*)(DWORD, LPCWSTR)>("D3DPERF_SetRegion")) fn(color, name);
}

} // extern "C"
