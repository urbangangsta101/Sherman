// Sherman - Windows Sockets 1.1 as the game sees it (its own shapes, not Linux's): see winabi/base.h.
#pragma once
#include "base.h"
struct in_addr { union { struct { BYTE s_b1, s_b2, s_b3, s_b4; } S_un_b; struct { WORD s_w1, s_w2; } S_un_w; DWORD S_addr; } S_un; };
#define s_addr S_un.S_addr
struct sockaddr { WORD sa_family; char sa_data[14]; };
struct sockaddr_in { short sin_family; WORD sin_port; struct in_addr sin_addr; char sin_zero[8]; };
struct hostent { char* h_name; char** h_aliases; short h_addrtype, h_length; char** h_addr_list; };
#define h_addr h_addr_list[0]
typedef struct WSAData { WORD wVersion, wHighVersion; char szDescription[257], szSystemStatus[129]; unsigned short iMaxSockets, iMaxUdpDg; char* lpVendorInfo; } WSADATA, *LPWSADATA;
typedef struct sockaddr SOCKADDR, *PSOCKADDR, *LPSOCKADDR;
typedef struct sockaddr_in SOCKADDR_IN, *PSOCKADDR_IN, *LPSOCKADDR_IN;
typedef struct hostent HOSTENT, *PHOSTENT, *LPHOSTENT;
typedef struct in_addr IN_ADDR, *PIN_ADDR, *LPIN_ADDR;
#define INVALID_SOCKET ((SOCKET)(~0))
#define SOCKET_ERROR (-1)
