# Build the mill and save a versioned .blend (compact output for headless runs).
import runpy, sys, os, bpy

args = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
out = args[0] if args else r"E:\gameset\mill_build.blend"
runpy.run_path(r"E:\gameset\build_mill.py", run_name="__main__")
bpy.ops.wm.save_as_mainfile(filepath=out)
print("SAVED_BLEND", out, os.path.getsize(out))
