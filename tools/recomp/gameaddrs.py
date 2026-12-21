# Reads src/gameaddrs.h: each game's addresses by field name (for the recompiler: the functions
# Sherman hooks stay original, the call sites it redirects are followed at run time).
import re

def load(path):
    s = open(path).read()
    st = s[s.index('struct GameAddrs {'):]
    st = st[:st.index('};')]
    fields = []
    for line in st.split('\n')[1:]:
        line = line.split('//')[0].strip()
        if not line: continue
        m = re.match(r'(const char\*|uint32_t)\s+(.*);', line)
        if not m: continue
        for f in m.group(2).split(','):
            fields.append(f.strip())
    games = {}
    for m in re.finditer(r'static const GameAddrs (\w+) = \{(.*?)\};', s, re.S):
        body = re.sub(r'//[^\n]*', '', m.group(2)).strip()
        q = body.index('"', 1)
        name = body[1:q]
        vals = [name] + [v.strip() for v in body[q + 1:].replace('\n', ' ').split(',') if v.strip()]
        d = {}
        for f, v in zip(fields, vals):
            d[f] = v.strip('"') if f == 'name' else int(v, 0)
        games[m.group(1)] = d
    return games

HOOKED_FUNCTIONS = ['projFn', 'setAspectFn', 'projMatrixFn', 'screenRayFn', 'vpPlanesFn', 'portalRectFn',
                    'keyDefaultsFn', 'skyDrawFn', 'keyDownFn', 'keyUpFn', 'remapEventFn', 'screenshotFn', 'texAnimFn', 'healthMsgFn']
REDIRECTED_CALLS = ['loadConstantsCallStart', 'loadConstantsCallCheat', 'nameDotCall1', 'nameDotCall2', 'messageDrawCall']

if __name__ == '__main__':
    import sys
    g = load(sys.argv[1])
    for k, d in g.items():
        print(k, d['name'], len(d), {f: hex(d[f]) for f in HOOKED_FUNCTIONS + REDIRECTED_CALLS})
