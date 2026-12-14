import sys, re, collections, xml.etree.ElementTree as ET
XML = sys.argv[1]
def ok(v):
    if not v: return True
    for part in v.split(','):
        part = part.strip()
        m = re.match(r'A(\d)XX(-)?(A(\d)XX)?$', part)
        if not m: continue
        lo = int(m.group(1)); hi = int(m.group(4)) if m.group(4) else (99 if m.group(2) else lo)
        if lo <= 7 <= hi: return True
    return False
names = {}
def strip(t): return t.split('}')[-1]
def walk(el, base, prefix):
    for c in el:
        t = strip(c.tag)
        if t in ('reg32','reg64') and ok(c.get('variants')):
            off = base + int(c.get('offset'),0)
            names.setdefault(off, prefix + c.get('name'))
            if t == 'reg64': names.setdefault(off+1, prefix + c.get('name') + '_HI')
        elif t == 'array' and ok(c.get('variants')) and c.get('offset'):
            off = base + int(c.get('offset'),0); stride = int(c.get('stride'),0); n = int(c.get('length'),0)
            for i in range(n):
                walk(c, off + i*stride, f"{prefix}{c.get('name')}[{i}].")
root = ET.parse(XML).getroot()
for d in root.iter():
    if strip(d.tag) == 'domain' and d.get('name') == 'A6XX':
        walk(d, 0, '')
def load(p):
    r = collections.defaultdict(lambda: collections.Counter())
    for line in open(p):
        if line.startswith('#'): continue
        reg, val, ctx, cnt = line.split()
        r[int(reg,16)][(int(val,16), ctx)] += int(cnt)
    return r
tu, st = load(sys.argv[2]), load(sys.argv[3])
pat = re.compile(sys.argv[4]) if len(sys.argv) > 4 else None
for reg in sorted(set(tu) | set(st)):
    n = names.get(reg, f'?{reg:05x}')
    if pat and not pat.search(n): continue
    tv = sorted({v for v,_ in tu.get(reg, {})}); sv = sorted({v for v,_ in st.get(reg, {})})
    if tv == sv: continue
    f = lambda vs: ' '.join(f'{v:08x}' for v in vs[:6]) + (' …' if len(vs) > 6 else '') if vs else '-'
    print(f'{reg:05x} {n:40s} tu[{f(tv)}]  stock[{f(sv)}]')
