import io

p = r"E:\gameset\Tools\art\s42\specs.py"
s = io.open(p, encoding="utf-8").read()

# Structural stacks and exhausts are painted housings on an Endfield machine.
# Leaving them bare Metal064 at 18-20 segments made the rusty pipe the most
# dominant object in every render, against a white painted body.
subs = [
    ("cyls=[(0.62, 0.94, 0.60, 2.66, 0.185, M, 18)]",
     "cyls=[(0.62, 0.94, 0.60, 2.66, 0.185, W, 18)]"),
    ("cyls=[(1.02, 0, 0.32, 2.22, 0.185, M, 20)]",
     "cyls=[(1.02, 0, 0.32, 2.22, 0.185, W, 20)]"),
    ("cyls=[(0.64, -0.34, 1.12, 1.50, 0.150, M, 16)]",
     "cyls=[(0.64, -0.34, 1.12, 1.50, 0.150, W, 16)]"),
    ("cyls=[(-0.46, -0.52, 0.34, 1.44, 0.185, M, 18),",
     "cyls=[(-0.46, -0.52, 0.34, 1.44, 0.185, W, 18),"),
    ("      (0.46, -0.52, 0.34, 1.44, 0.185, M, 18)],",
     "      (0.46, -0.52, 0.34, 1.44, 0.185, W, 18)],"),
]

for a, b in subs:
    if a in s:
        s = s.replace(a, b)
        print("patched:", a[:50])
    else:
        print("MISS   :", a[:50])

io.open(p, "w", encoding="utf-8").write(s)
