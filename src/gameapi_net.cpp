// Sherman - the game's networking (the original's multiplayer; WSOCK32, Winsock 1.1, imported by
// ordinal) on Sherman's own layer (see platform.h). The byte-order helpers are Sherman's own.
#include "common.h"
#include "platform.h"
#include "winabi_net.h"

void AddOverrideOrdinal(const char* dll, WORD ord, void* fn);

static int WINAPI Api_WSAStartup(WORD v, LPWSADATA d) { Log("game: networking started (Winsock %d.%d)", LOBYTE(v), HIBYTE(v)); return plat::NetStartup(v, d); }
static int WINAPI Api_WSACleanup() { return plat::NetCleanup(); }
static int WINAPI Api_WSAGetLastError() { return plat::NetLastError(); }
static SOCKET WINAPI Api_socket(int f, int t, int p) { return (SOCKET)plat::NetSocket(f, t, p); }
static int WINAPI Api_closesocket(SOCKET s) { return plat::NetClose(s); }
static int WINAPI Api_bind(SOCKET s, const sockaddr* a, int l) { return plat::NetBind(s, a, l); }
static int WINAPI Api_listen(SOCKET s, int b) { return plat::NetListen(s, b); }
static SOCKET WINAPI Api_accept(SOCKET s, sockaddr* a, int* l) { return (SOCKET)plat::NetAccept(s, a, l); }
static int WINAPI Api_connect(SOCKET s, const sockaddr* a, int l) { return plat::NetConnect(s, a, l); }
static int WINAPI Api_send(SOCKET s, const char* b, int l, int f) { return plat::NetSend(s, b, l, f); }
static int WINAPI Api_recv(SOCKET s, char* b, int l, int f) { return plat::NetRecv(s, b, l, f); }
static int WINAPI Api_sendto(SOCKET s, const char* b, int l, int f, const sockaddr* to, int tl) { return plat::NetSendTo(s, b, l, f, to, tl); }
static int WINAPI Api_recvfrom(SOCKET s, char* b, int l, int f, sockaddr* from, int* fl) { return plat::NetRecvFrom(s, b, l, f, from, fl); }
static int WINAPI Api_setsockopt(SOCKET s, int lv, int n, const char* v, int l) { return plat::NetSetOption(s, lv, n, v, l); }
static int WINAPI Api_ioctlsocket(SOCKET s, long c, u_long* a) { return plat::NetIoctl(s, c, a); }
static int WINAPI Api_getpeername(SOCKET s, sockaddr* a, int* l) { return plat::NetPeerName(s, a, l); }
static int WINAPI Api_getsockname(SOCKET s, sockaddr* a, int* l) { return plat::NetSockName(s, a, l); }
static int WINAPI Api_gethostname(char* n, int l) { return plat::NetHostName(n, l); }
static hostent* WINAPI Api_gethostbyname(const char* n) { return (hostent*)plat::NetHostByName(n); }
static hostent* WINAPI Api_gethostbyaddr(const char* a, int l, int t) { return (hostent*)plat::NetHostByAddr(a, l, t); }
static unsigned long WINAPI Api_inet_addr(const char* t) { return plat::NetParseAddress(t); }
static char* WINAPI Api_inet_ntoa(in_addr a) { return plat::NetAddressText(a.s_addr); }
// network byte order is big-endian; the game's machine is little-endian
static u_short WINAPI Api_htons(u_short v) { return (u_short)((v >> 8) | (v << 8)); }
static u_short WINAPI Api_ntohs(u_short v) { return (u_short)((v >> 8) | (v << 8)); }

void RegisterNetApi() {
    const char* d = "WSOCK32.dll";
    // (WSOCK32's ordinals, as the game imports them)
    AddOverrideOrdinal(d, 115, (void*)Api_WSAStartup);
    AddOverrideOrdinal(d, 116, (void*)Api_WSACleanup);
    AddOverrideOrdinal(d, 111, (void*)Api_WSAGetLastError);
    AddOverrideOrdinal(d, 23, (void*)Api_socket);
    AddOverrideOrdinal(d, 3, (void*)Api_closesocket);
    AddOverrideOrdinal(d, 2, (void*)Api_bind);
    AddOverrideOrdinal(d, 13, (void*)Api_listen);
    AddOverrideOrdinal(d, 1, (void*)Api_accept);
    AddOverrideOrdinal(d, 4, (void*)Api_connect);
    AddOverrideOrdinal(d, 19, (void*)Api_send);
    AddOverrideOrdinal(d, 16, (void*)Api_recv);
    AddOverrideOrdinal(d, 20, (void*)Api_sendto);
    AddOverrideOrdinal(d, 17, (void*)Api_recvfrom);
    AddOverrideOrdinal(d, 21, (void*)Api_setsockopt);
    AddOverrideOrdinal(d, 12, (void*)Api_ioctlsocket);
    AddOverrideOrdinal(d, 5, (void*)Api_getpeername);
    AddOverrideOrdinal(d, 6, (void*)Api_getsockname);
    AddOverrideOrdinal(d, 57, (void*)Api_gethostname);
    AddOverrideOrdinal(d, 52, (void*)Api_gethostbyname);
    AddOverrideOrdinal(d, 51, (void*)Api_gethostbyaddr);
    AddOverrideOrdinal(d, 10, (void*)Api_inet_addr);
    AddOverrideOrdinal(d, 11, (void*)Api_inet_ntoa);
    AddOverrideOrdinal(d, 9, (void*)Api_htons);
    AddOverrideOrdinal(d, 15, (void*)Api_ntohs);
}
