#pragma once
#include <windows.h>

// Called once from DllMain: reads the INI and redirects the window/cursor calls.
void videoInit(HMODULE self);

// Called with every IDirect3D9 created, so its devices can be kept windowed.
void videoHook(void* d3d9);
