// Sherman - Windows' multimedia types (waveOut/waveIn, mmio, MCI, the multimedia timer): Windows'
// own headers in the Windows build, Sherman's declarations elsewhere (winabi/mm.h).
#pragma once
#include "winabi.h"
#ifdef _WIN32
#include <mmsystem.h>
#include <mmreg.h>
#else
#include "winabi/mm.h"
#endif
