// Sherman - Windows Sockets 1.1 as the game uses it: Windows' own header in the Windows build,
// Sherman's declarations elsewhere (winabi/net.h).
#pragma once
#include "winabi.h"
#ifdef _WIN32
#include <winsock.h>
#else
#include "winabi/net.h"
#endif
