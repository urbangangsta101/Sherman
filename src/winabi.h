// Sherman - where the shared code gets Windows' types, structures and constants from: Windows'
// own headers in the Windows build; Sherman's own declarations of them elsewhere (winabi/),
// which are the same shapes and values (checked by test/winabi_layout.py).
#pragma once
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define DIRECTDRAW_VERSION 0x0500
#define DIRECT3D_VERSION 0x0500
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>
#else
#include "winabi/base.h"
#include "winabi/dx.h"
#endif
