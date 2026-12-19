#!/usr/bin/env python3
# Sherman: the DirectX 5 interfaces the game talks to Sherman through (DirectDraw, Direct3D,
# DirectSound), for the builds that are not for Windows (src/winabi/dx_interfaces.h): each
# interface's methods in Windows' order with their argument types, read from the MinGW-w64
# headers (only the method names, their order and the argument types are taken: that is the
# interface the game was compiled against). test/winabi_layout.py checks the result.
#   python3 tools/winabi_interfaces.py [include dir]
import os, re, sys
inc = sys.argv[1] if len(sys.argv) > 1 else '/usr/share/mingw-w64/include'
here = os.path.dirname(os.path.abspath(__file__))
WANT = [('ddraw.h', ['IDirectDraw', 'IDirectDraw2', 'IDirectDrawSurface', 'IDirectDrawSurface2', 'IDirectDrawSurface3',
                     'IDirectDrawPalette', 'IDirectDrawClipper']),
        ('d3d.h', ['IDirect3D', 'IDirect3D2', 'IDirect3DDevice', 'IDirect3DDevice2', 'IDirect3DViewport', 'IDirect3DViewport2',
                   'IDirect3DTexture', 'IDirect3DTexture2', 'IDirect3DMaterial', 'IDirect3DMaterial2', 'IDirect3DLight',
                   'IDirect3DExecuteBuffer']),
        ('dsound.h', ['IDirectSound', 'IDirectSoundBuffer', 'IDirectSound3DBuffer', 'IDirectSound3DListener',
                      'IDirectSoundNotify', 'IDirectSoundCapture', 'IDirectSoundCaptureBuffer'])]
out = ['// Sherman - the DirectX 5 interfaces (made by tools/winabi_interfaces.py; do not edit).',
       '#pragma once', '']
names = [n for _, l in WANT for n in l]
for n in names: out.append('struct %s;' % n)
out.append('')
types = set()
def strip_name(p):
    p = p.strip()
    if p in ('', 'THIS', 'void'): return None
    m = re.match(r'^(.*?)([A-Za-z_][A-Za-z0-9_]*)\s*(\[[^\]]*\])?$', p)
    t = m.group(1).strip() if m and m.group(1).strip() else p
    if m and m.group(3): t += ' *'
    t = re.sub(r'\s+', ' ', t).replace(' *', '*').replace('* *', '**')
    return t
for hdr, ifaces in WANT:
    text = open(os.path.join(inc, hdr)).read()
    for n in ifaces:
        m = re.search(r'DECLARE_INTERFACE_\(%s,\s*(\w+)\)\s*\{(.*?)\n\};' % n, text, re.S)
        if not m: sys.exit('not found: ' + n)
        base, body = m.group(1), m.group(2)
        out.append('struct %s : public %s {' % (n, base))
        for mm in re.finditer(r'STDMETHOD(_\(([^,]+),\s*(\w+)\)|\((\w+)\))\s*\((.*?)\)\s*PURE;', body, re.S):
            ret = mm.group(2).strip() if mm.group(2) else 'HRESULT'
            meth = mm.group(3) or mm.group(4)
            if meth in ('QueryInterface', 'AddRef', 'Release'): continue
            args = mm.group(5).replace('THIS_', '').replace('THIS', '')
            ts = [strip_name(a) for a in args.split(',')] if args.strip() else []
            ts = [t for t in ts if t]
            for t in ts: types.add(t.rstrip('*').strip().replace('const ', ''))
            out.append('    virtual %s __stdcall %s(%s) = 0;' % (ret, meth, ', '.join(ts)))
        out.append('};')
open(os.path.join(here, '..', 'src', 'winabi', 'dx_interfaces.h'), 'w').write('\n'.join(out) + '\n')
print('\n'.join(sorted(types)))
