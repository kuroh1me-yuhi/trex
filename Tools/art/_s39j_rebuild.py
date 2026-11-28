# -*- coding: utf-8 -*-
"""Rebuild s39_body_v2.py from the ASCII working copy.

1. drop the destroyed module header (everything before `import bpy`)
2. re-split the 8 places where a Chinese comment swallowed the next code line
   (the ANSI round-trip ate a newline at each one)
3. sanitize the docstring spans whose quote was eaten
4. ast.parse and report
"""
import ast
import io
import re

SRC = r"E:\gameset\Tools\art\_s39j_ascii.py"
DST = r"E:\gameset\Tools\art\s39_body_v2.py"

TOKENS = [
    ('gl = sorted(isl("glove")', "    "),
    ("A.update(dict(", "    "),
    ('A["_ok"] = True', "    "),
    ("TORSO = [(z, cx, cy", "    "),
    ("TORSO = [", "    "),
    ("for sy in (1, -1):", "    "),
    ('for hip, mid_pt in ((A["HIPL"]', "    "),
    ("for kne, calf, ank, prof in (", "    "),
    ("def stage_body():", ""),
]

lines = io.open(SRC, encoding="utf-8").read().split("\n")

# 1. drop the header
start = 0
for i, ln in enumerate(lines):
    if ln.startswith("import ") or ln.startswith("from "):
        start = i
        break
body = lines[start:]
print("header dropped: %d lines, body %d lines" % (start, len(body)))

# 2. re-split merged comment/code lines
out = []
hits = 0
for ln in body:
    st = ln.lstrip()
    if st.startswith("#"):
        for tok, ind in TOKENS:
            k = ln.find(tok)
            if k >= 0:
                out.append(ln[:k].rstrip())
                out.append(ind + ln[k:])
                hits += 1
                break
        else:
            out.append(ln)
    else:
        out.append(ln)
print("splits: %d" % hits)

# 3. sanitize docstring spans whose quotes were eaten
CODEISH = re.compile(r"^\s*(def |for |if |return |import |from |[A-Za-z_][\w]*\s*[=(]|#)")
clean = []
i = 0
n = len(out)
spans = 0
while i < n:
    ln = out[i]
    if ln.count('"""') == 1:
        j = i + 1
        while j < n and '"""' not in out[j]:
            j += 1
        span = out[i:j + 1]
        bad = "?" in "\n".join(span)
        code = any(CODEISH.match(s) and not s.lstrip().startswith("#")
                   for s in span[1:])
        if bad and not code and j < n:
            ind = ln[:len(ln) - len(ln.lstrip())]
            clean.append(ind + '"""Legacy note: original Chinese text lost in an '
                               'encoding round-trip."""')
            spans += 1
            i = j + 1
            continue
        if bad and code:
            print("!! span %d..%d has code inside, leaving it alone" % (i + 1, j + 1))
    clean.append(ln)
    i += 1
print("docstring spans sanitized: %d" % spans)

s = ("# -*- coding: utf-8 -*-\n"
     '"""PLACEHOLDER-HEADER"""\n' + "\n".join(clean))
io.open(DST, "w", encoding="utf-8", newline="\n").write(s)
print("written %d chars, %d lines" % (len(s), s.count("\n") + 1))
try:
    ast.parse(s)
    print("AST OK")
except SyntaxError as e:
    print("SyntaxError line %s col %s: %s" % (e.lineno, e.offset, e.msg))
    L = s.split("\n")
    for k in range(max(0, e.lineno - 5), min(len(L), e.lineno + 4)):
        print("%4d| %s" % (k + 1, L[k]))
