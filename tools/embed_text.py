# Writes a C++ header holding text files as strings:  embed_text.py <out.h> <name>=<file> ...
import sys
with open(sys.argv[1], 'w') as w:
    w.write('// made by tools/embed_text.py\n#pragma once\n')
    for a in sys.argv[2:]:
        name, path = a.split('=', 1)
        data = open(path, 'rb').read()
        w.write('static const char %s[] = \n' % name)
        for k in range(0, len(data), 64):
            w.write('    "' + ''.join('\\x%02x' % c for c in data[k:k + 64]) + '"\n')
        w.write(';\n')
