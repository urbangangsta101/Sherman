#!/usr/bin/env python3
# Sherman: checks Sherman's own declarations of Windows' types (src/winabi/) against Windows'
# headers. One program prints, for every structure declared there, its size and the offset of
# every field, and for every interface the place of every method; it is built twice - against
# Windows' headers (MinGW-w64, run under Wine) and against src/winabi (32-bit Linux) - and the
# two outputs must be the same.
#   python3 test/winabi_layout.py          (needs i686-w64-mingw32-g++, g++ -m32 and wine)
import os, re, subprocess, sys, tempfile
root = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
hdrs = ['base.h', 'dx.h', 'mm.h', 'net.h']
structs = []                                     # (name, [fields])
for h in hdrs:
    text = open(os.path.join(root, 'src', 'winabi', h)).read()
    text = re.sub(r'//[^\n]*', '', text)
    for m in re.finditer(r'typedef\s+(?:struct|union)\s+\w*\s*\{', text):
        i, depth = m.end(), 1
        while depth:
            depth += {'{': 1, '}': -1}.get(text[i], 0); i += 1
        body = text[m.end():i - 1]
        names = re.match(r'\s*([A-Za-z_]\w*)', text[i:]).group(1)
        flat = re.sub(r'(union|struct)\s*\{', ' ', body).replace('}', ';')
        flat = re.sub(r';\s*\w+\s*;', ';', flat)               # (a named union: its fields are reached through it)
        fields = []
        for decl in flat.split(';'):
            decl = decl.strip()
            if not decl: continue
            decl = re.sub(r'\([^)]*\)\s*\([^)]*\)', '', decl)  # (function pointer types)
            decl = re.sub(r'\[[^\]]*\]', '', decl)                 # (array sizes)
            parts = decl.split(',')
            first = re.findall(r'[A-Za-z_]\w*', parts[0])
            if len(first) < 2: continue
            fields.append(first[-1])
            for p in parts[1:]:
                n = re.findall(r'[A-Za-z_]\w*', p)
                if n: fields.append(n[0])
        structs.append((names, fields))
named_unions = {'SYSTEM_INFO', 'IMAGE_SECTION_HEADER', 'IMAGE_THUNK_DATA32', 'in_addr'}
ifaces = []
text = open(os.path.join(root, 'src', 'winabi', 'dx_interfaces.h')).read()
for m in re.finditer(r'struct (\w+) : public (\w+) \{(.*?)\n\};', text, re.S):
    ifaces.append((m.group(1), re.findall(r'__stdcall (\w+)\(', m.group(3))))
lines = []
for n, fs in structs:
    if n in ('GUID',): fs = ['Data1', 'Data2', 'Data3', 'Data4']
    lines.append('    printf("%s %%u\\n", (unsigned)sizeof(%s));' % (n, n))
    for f in fs:
        if n == 'IMAGE_SECTION_HEADER' and f in ('PhysicalAddress', 'VirtualSize'): f = 'Misc'
        if n == 'IMAGE_THUNK_DATA32': f = 'u1'
        if n == 'in_addr': f = 'S_un'
        lines.append('    printf("  %s.%s %%u\\n", (unsigned)offsetof(%s, %s));' % (n, f, n, f))
for n, ms in ifaces:
    for meth in ms:
        lines.append('    printf("%s::%s %%ld\\n", Slot(&%s::%s));' % (n, meth, n, meth))
prog = r'''#include <stddef.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define DIRECTDRAW_VERSION 0x0500
#define DIRECT3D_VERSION 0x0500
#include <winsock.h>
#include <windows.h>
#include <mmsystem.h>
#include <mmreg.h>
#include <ddraw.h>
#include <d3d.h>
#include <dsound.h>
#else
#include "winabi/base.h"
#include "winabi/dx.h"
#include "winabi/mm.h"
#include "winabi/net.h"
#endif
template <class P> static long Slot(P p) { long v; memcpy(&v, &p, sizeof v); return (v - 1) / (long)sizeof(void*); }
#define in_addr struct in_addr
#define sockaddr struct sockaddr
#define sockaddr_in struct sockaddr_in
#define hostent struct hostent
int main() {
''' + '\n'.join(lines) + '\n}\n'
d = tempfile.mkdtemp()
src = os.path.join(d, 'layout.cpp'); open(src, 'w').write(prog)
win, lin = os.path.join(d, 'win.exe'), os.path.join(d, 'lin')
r1 = subprocess.run(['i686-w64-mingw32-g++', '-std=c++17', '-w', src, '-o', win, '-static'], capture_output=True, text=True)
r2 = subprocess.run(['g++', '-m32', '-std=c++17', '-w', '-I' + os.path.join(root, 'src'), src, '-o', lin], capture_output=True, text=True)
if r1.returncode or r2.returncode: print(r1.stderr[-3000:], r2.stderr[-3000:]); sys.exit(1)
a = subprocess.run(['wine', win], capture_output=True, text=True).stdout.replace('\r', '').split('\n')
b = subprocess.run([lin], capture_output=True, text=True).stdout.split('\n')
diff = [(x, y) for x, y in zip(a, b) if x != y]
for x, y in diff: print('Windows: %-50s Sherman: %s' % (x, y))
print('%d structures, %d interfaces, %d lines compared: %s' % (len(structs), len(ifaces), len(a), 'all the same' if not diff and len(a) == len(b) else '%d differ' % len(diff)))
sys.exit(1 if diff or len(a) != len(b) else 0)
