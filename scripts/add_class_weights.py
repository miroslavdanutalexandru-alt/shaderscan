"""Append per-class template weights (W lines) to profiles\r2_profile.inc / r3_profile.inc.

Learned from the recorded (played, not shaderscan-generated) pipelines of a port's RPCS3 cache: for every T template
already in the profile, how often each fragment-program class (fp ctrl & 0xCE) was drawn with it. Emulator state
statistics only, like the rest of the profile.
usage: add_class_weights.py <profile.inc> <shaders_cache dir>
"""
import os, re, struct, sys
from collections import Counter, defaultdict


def generated(cache):
    s = set()
    p = os.path.join(cache, 'shaderscan_manifest.txt')
    if os.path.exists(p):
        for l in open(p, errors='replace'):
            if l.startswith('P '):
                s.add(l.strip().rsplit('/', 1)[1].upper())
    return s


def main(inc, cache):
    gen = generated(cache)
    d = os.path.join(cache, 'pipelines', 'vulkan', 'v1.95')
    w = defaultdict(Counter)
    n = 0
    for f in os.listdir(d):
        if f.upper() in gen:
            continue
        b = open(os.path.join(d, f), 'rb').read()
        if len(b) != 672:
            continue
        ctrl, td = struct.unpack_from('<II', b, 192)
        light, shadow, redir, ms = struct.unpack_from('<HHHH', b, 208)
        if shadow or redir or ms:
            continue
        key = (1 if td else 0, ctrl & ~0xFF & 0xFFFFFFFF, 1 if (light >> 1) & 0x3FF else 0, b[216])
        w[key][ctrl & 0xCE] += 1
        n += 1
    text = open(inc, 'rb').read().decode('utf-8')
    nl = '\r\n' if '\r\n' in text else '\n'
    text = re.sub(r'\t"W [^"]*",' + re.escape(nl), '', text)
    keys = []
    for m in re.finditer(r'"T (\d+) ([0-9a-f]+) (\d+) (\d+) ', text):
        keys.append((int(m.group(1)), int(m.group(2), 16), int(m.group(3)), int(m.group(4))))
    lines = []
    for k in keys:
        for cls, c in sorted(w.get(k, {}).items()):
            lines.append('\t"W %u %x %u %u %x %u",' % (k[0], k[1], k[2], k[3], cls, c))
    anchor = '\tnullptr };'
    assert anchor in text
    text = text.replace(anchor, nl.join(lines) + nl + anchor)
    open(inc, 'wb').write(text.encode('utf-8'))
    print(inc, n, 'recorded pipelines,', len(lines), 'W lines')


main(sys.argv[1], sys.argv[2])
