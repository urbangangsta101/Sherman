#!/usr/bin/env python3
# Sherman: the values of the Windows constants the shared code uses, for the builds that are not
# for Windows (src/winabi/consts.h), taken from Windows' own headers: a small program built
# against them (MinGW-w64) prints each value, and run (Windows, or Wine) its output becomes the
# header. The names are listed in tools/winabi_names.txt.
#   python3 tools/winabi_consts.py            (needs i686-w64-mingw32-g++ and wine)
import os, subprocess, sys, tempfile
here = os.path.dirname(os.path.abspath(__file__))
names = [l.split('#')[0].strip() for l in open(os.path.join(here, 'winabi_names.txt'))]
names = sorted(set(n for n in names if n))
guids = sorted(set(l.split('#')[0].strip() for l in open(os.path.join(here, 'winabi_guids.txt')) if l.split('#')[0].strip()))
hdr = '''#define WIN32_LEAN_AND_MEAN
#define DIRECTDRAW_VERSION 0x0500
#define DIRECT3D_VERSION 0x0500
#include <winsock.h>
#include <windows.h>
#include <mmsystem.h>
#include <ddraw.h>
#include <d3d.h>
#include <dsound.h>
#include <stdio.h>
'''
body = ''.join('    printf("%%s %%lld %%d\\n", "%s", (long long)(%s), (int)sizeof(%s));\n' % (n, n, n) for n in names)
body += ''.join('    { const GUID& g = %s; printf("GUID %s %%08lx %%04x %%04x", g.Data1, g.Data2, g.Data3); for (int i = 0; i < 8; i++) printf(" %%02x", g.Data4[i]); printf("\\n"); }\n' % (n, n) for n in guids)
d = tempfile.mkdtemp()
src, exe = os.path.join(d, 'dump.cpp'), os.path.join(d, 'dump.exe')
open(src, 'w').write(hdr + 'int main() {\n' + body + '}\n')
subprocess.run(['i686-w64-mingw32-g++', '-std=c++17', src, '-o', exe, '-static', '-ldxguid', '-ldsound', '-luuid'], check=True)
out = subprocess.run(['wine', exe], capture_output=True, text=True, check=True).stdout.split('\n')
lines = ['// Sherman - the values of the Windows constants the shared code uses (made by',
         '// tools/winabi_consts.py from Windows\' own headers; do not edit).', '#pragma once']
for l in out:
    if not l.strip(): continue
    if l.startswith('GUID '):
        p = l.split()
        lines.append('inline const GUID %s = { 0x%s, 0x%s, 0x%s, { %s } };' % (p[1], p[2], p[3], p[4], ', '.join('0x' + x for x in p[5:13])))
        continue
    n, v, size = l.split(); v = int(v)
    if v < 0: s = '((int)0x%08X)' % (v & 0xffffffff)
    elif v > 0x7fffffff: s = '0x%Xu' % v
    else: s = '%d' % v if v < 4096 else '0x%X' % v
    lines.append('#define %s %s' % (n, s))
open(os.path.join(here, '..', 'src', 'winabi', 'consts.h'), 'w').write('\n'.join(lines) + '\n')
print(len(lines) - 3, 'constants')
