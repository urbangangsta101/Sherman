#!/usr/bin/env python3
# Builds Sherman's translations (lang/<language>.txt) into build/lang_tables.inc for src/lang.cpp,
# and checks them.
#
# A language file is UTF-8, one text a line:   English text = translation
#   - "#" at the start of a line: a comment; blank lines are ignored.
#   - \n in either side: a line break; a translation may also be left out (the English is shown).
#   - Placeholders (%d, %s, %u ...) must be the same, in the same order, as in the English text:
#     the build stops otherwise, as a wrong one could crash Sherman.
#
# Usage: lang_build.py <output .inc> <lang/french.txt> [<lang/german.txt> ...]
#        lang_build.py --missing <lang file> <source files ...>   (the texts with no translation)
import re
import sys

FMT = re.compile(r'%[-+ #0]*(?:\d+|\*)?(?:\.(?:\d+|\*))?(?:hh|h|ll|l|L|z|j|t|I64)?[diouxXeEfgGcspn%]')


def parse(path):
    pairs, errors = [], []
    for n, raw in enumerate(open(path, encoding='utf-8'), 1):
        line = raw.rstrip('\r\n')
        if not line.strip() or line.lstrip().startswith('#'):
            continue
        if ' = ' not in line:
            errors.append('%s:%d: no " = " between the English and the translation' % (path, n))
            continue
        en, tr = line.split(' = ', 1)
        en, tr = en.replace('\\n', '\n'), tr.replace('\\n', '\n')
        if FMT.findall(en) != FMT.findall(tr):
            errors.append('%s:%d: the placeholders differ: %s / %s' % (path, n, FMT.findall(en), FMT.findall(tr)))
        pairs.append((en, tr))
    seen = {}
    for en, tr in pairs:
        if en in seen and seen[en] != tr:
            errors.append('%s: "%s" is translated twice, differently' % (path, en))
        seen[en] = tr
    return seen, errors


def c_string(s):
    b = s.encode('utf-8')
    out = '"'
    for c in b:
        if c == 0x22: out += '\\"'
        elif c == 0x5C: out += '\\\\'
        elif c == 0x0A: out += '\\n'
        elif c == 0x0D: out += '\\r'
        elif 32 <= c < 127: out += chr(c)
        else: out += '\\%03o' % c
    return out + '"'


def source_texts(paths):
    # the texts Sherman translates: those in TR("...") / TRF("...") and, in the menus, every
    # literal in capitals (the menus translate what they draw)
    texts = []
    lit = r'"((?:[^"\\]|\\.)*)"'
    for p in paths:
        s = open(p, encoding='utf-8', errors='replace').read()
        s = re.sub(r'//[^\n]*', '', s)
        for m in re.finditer(r'\bTRF?\(\s*((?:' + lit + r'\s*)+)', s):
            parts = re.findall(lit, m.group(1))
            t = bytes(''.join(parts), 'utf-8').decode('unicode_escape')
            if t not in texts: texts.append(t)
        if p.endswith('menu.cpp'):
            for m in re.finditer(lit, s):
                t = m.group(1)
                if re.search('[A-Z]{2}', t) and not re.search('[a-z]', t) and t not in texts:
                    texts.append(bytes(t, 'utf-8').decode('unicode_escape'))
    return texts


def main():
    if sys.argv[1] == '--missing':
        table, errors = parse(sys.argv[2])
        for t in source_texts(sys.argv[3:]):
            if t not in table:
                print(t.replace('\n', '\\n'))
        return
    out, files = sys.argv[1], sys.argv[2:]
    all_errors, body = [], []
    names = []
    for f in files:
        name = re.sub(r'\.txt$', '', f.replace('\\', '/').split('/')[-1]).lower()
        table, errors = parse(f)
        all_errors += errors
        names.append(name)
        body.append('static const LangPair kLang_%s[] = {' % name)
        for en, tr in table.items():
            body.append('    { %s, %s },' % (c_string(en), c_string(tr)))
        body.append('    { nullptr, nullptr }\n};')
    if all_errors:
        for e in all_errors: print(e, file=sys.stderr)
        sys.exit(1)
    body.append('static const LangTable kLangTables[] = {')
    for n in names:
        body.append('    { "%s", kLang_%s },' % (n, n))
    body.append('    { nullptr, nullptr }\n};')
    with open(out, 'w', encoding='utf-8') as fo:
        fo.write('// made by tools/lang_build.py from lang/*.txt: do not edit\n' + '\n'.join(body) + '\n')


if __name__ == '__main__':
    main()
