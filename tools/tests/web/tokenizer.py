# SPDX-License-Identifier: GPL-2.0-or-later
# The html5lib tokenizer tests against libweb's tokenizer (tools/tests/web/tokenizer.c).
#   python3 tools/tests/web/tokenizer.py TOKENIZER_EXE HTML5LIB_TESTS/tokenizer [v]
# The xmlViolation tests run with XML coercion on. Parse errors are not compared (the
# tokenizer does not report them). Inputs with a lone surrogate cannot be written in
# UTF-8 and are counted as not run.
import json, glob, sys, subprocess, re
exe, tdir = sys.argv[1], sys.argv[2]
verbose = len(sys.argv) > 3
SN = {'Data state': 'data', 'PLAINTEXT state': 'plaintext', 'RCDATA state': 'rcdata', 'RAWTEXT state': 'rawtext', 'Script data state': 'script', 'CDATA section state': 'cdata'}
def unesc(s): return re.sub(r'\\u([0-9a-fA-F]{4})', lambda m: chr(int(m.group(1), 16)), s)
def H(x): return '' if x == '-' else bytes.fromhex(x).decode('utf-8', 'surrogatepass')
cases = []; inp = bytearray(); skipped = 0
for f in sorted(glob.glob(tdir + '/*.test')):
    d = json.load(open(f))
    for key, tests in d.items():
        xml = '+xml' if key == 'xmlViolationTests' else ''
        for t in tests:
            i, out = t['input'], t['output']
            if t.get('doubleEscaped'):
                i = unesc(i)
            i = i.replace('\r\n', '\n').replace('\r', '\n')
            try: b = i.encode('utf-8')
            except UnicodeEncodeError: skipped += len(t.get('initialStates', [1])); continue
            for st in t.get('initialStates', ['Data state']):
                bb = b'<![CDATA[' + b if st == 'CDATA section state' else b
                inp += ('%s%s %s %d\n' % (SN[st], xml, t.get('lastStartTag', '-'), len(bb))).encode() + bb
                cases.append((f.split('/')[-1], t, st, out))
res = subprocess.run([exe], input=bytes(inp), capture_output=True)
if res.returncode: print(res.stderr.decode()[-3000:]); sys.exit(1)
blocks = res.stdout.decode().split('--\n')
assert len(blocks) == len(cases) + 1, (len(blocks), len(cases))
def norm_exp(t, out):
    r = []
    de = t.get('doubleEscaped')
    u = (lambda x: unesc(x) if (de and isinstance(x, str)) else x)
    for o in out:
        k = o[0]
        if k == 'Character':
            if r and r[-1][0] == 'C': r[-1] = ('C', r[-1][1] + u(o[1]))
            else: r.append(('C', u(o[1])))
        elif k == 'Comment': r.append(('M', u(o[1])))
        elif k == 'ProcessingInstruction': r.append(('P', u(o[1]), u(o[2])))
        elif k == 'EndTag': r.append(('E', u(o[1])))
        elif k == 'StartTag': r.append(('S', u(o[1]), {u(a): u(b) for a, b in o[2].items()}, bool(o[3]) if len(o) > 3 else False))
        elif k == 'DOCTYPE': r.append(('D', u(o[1]) if o[1] is not None else None, u(o[2]) if o[2] is not None else None, u(o[3]) if o[3] is not None else None, bool(o[4])))
    return r
def norm_got(block):
    r = []
    for line in block.split('\n'):
        if not line: continue
        p = line.split(' ')
        if p[0] == 'C':
            if r and r[-1][0] == 'C': r[-1] = ('C', r[-1][1] + H(p[1]))
            else: r.append(('C', H(p[1])))
        elif p[0] == 'M': r.append(('M', H(p[1])))
        elif p[0] == 'P': r.append(('P', H(p[1]), H(p[2])))
        elif p[0] == 'E': r.append(('E', H(p[1])))
        elif p[0] == 'S': r.append(('S', H(p[1]), {H(p[i]): H(p[i + 1]) for i in range(3, len(p), 2)}, p[2] == '1'))
        elif p[0] == 'D': r.append(('D', H(p[5]) if p[1] == '1' else None, H(p[6]) if p[2] == '1' else None, H(p[7]) if p[3] == '1' else None, p[4] == '1'))
    return r
ok = bad = 0; per = {}
for (f, t, st, out), b in zip(cases, blocks):
    e, g = norm_exp(t, out), norm_got(b)
    good = e == g
    ok += good; bad += not good
    a = per.setdefault(f, [0, 0]); a[0 if good else 1] += 1
    if not good and verbose: print('FAIL', f, '|', t['description'], '|', st, '\n  in ', repr(t['input']), '\n  exp', e, '\n  got', g)
for f in sorted(per): print('%-32s %5d pass %4d fail' % (f, per[f][0], per[f][1]))
print('tokenizer: %d passed, %d failed, %d not run (input has a lone surrogate)' % (ok, bad, skipped))
