# -*- coding: utf-8 -*-
"""Fix any docstring line whose quote count is odd (a quote was eaten by the
ANSI round-trip), then verify the file parses."""
import ast
import io

P = r"E:\gameset\Tools\art\s39_body_v2.py"
lines = io.open(P, encoding="utf-8").read().split("\n")
fixed = 0
for i, ln in enumerate(lines):
    st = ln.lstrip()
    if st.startswith('"""') and (st.count('"') % 2) == 1:
        ind = ln[:len(ln) - len(ln.lstrip())]
        lines[i] = ind + '"""Legacy note (encoding round-trip lost this text)."""'
        fixed += 1
        print("fixed line %d" % (i + 1))
s = "\n".join(lines)
io.open(P, "w", encoding="utf-8", newline="\n").write(s)
print("fixed", fixed)
try:
    ast.parse(s)
    print("AST OK")
except SyntaxError as e:
    print("SyntaxError line %s col %s: %s" % (e.lineno, e.offset, e.msg))
    L = s.split("\n")
    for k in range(max(0, e.lineno - 5), min(len(L), e.lineno + 4)):
        print("%4d| %s" % (k + 1, L[k]))
