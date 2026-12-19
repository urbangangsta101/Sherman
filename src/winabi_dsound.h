// Sherman - DirectSound's types: Windows' own header in the Windows build; elsewhere they are in
// winabi/dx.h (with DirectDraw's and Direct3D's).
#pragma once
#include "winabi_mm.h"
#ifdef _WIN32
#include <dsound.h>
#endif
