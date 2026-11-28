# -*- coding: utf-8 -*-
"""List comment lines that still carry a swallowed code line."""
import io
import re

P = r"E:\gameset\Tools\art\s39_body_v2.py"
lines = io.open(P, encoding="utf-8").read().split("\n")
pat = re.compile(r"\s{3,}([A-Za-z_][\w]*\s*[=,\[\(]|for\s|if\s|return\s|def\s|[A-Za-z_][\w]*\.[A-Za-z_])")
for i, ln in enumerate(lines, 1):
    st = ln.strip()
    if not st.startswith("#"):
        continue
    m = None
    for m2 in pat.finditer(ln):
        m = m2
    if m:
        print("%4d| %s" % (i, ln))
        print("      tail: %r" % ln[m.start():])
