# PlatformIO pre-build script (Overpass): M5GFX asks the P4's DPI driver for three framebuffer
# pages instead of one (the driver's most), for page flipping (lib/overhead_shared/src/screen.h, page mode). Edits
# the downloaded library in .pio/libdeps in place, once; idempotent. Without it the app still
# runs: screen::pagesAvailable() is false and screens push through the canvas as before.
Import("env")  # noqa: F821
import glob
import os
import re

root = env.subst("$PROJECT_LIBDEPS_DIR/$PIOENV")  # noqa: F821
for inl in glob.glob(os.path.join(root, "M5GFX*", "src", "lgfx", "v1", "platforms", "esp32p4", "Panel_DSI.inl")):
    text = open(inl, encoding="utf-8").read()
    new = "dpi_config.num_fbs = 3;  // Overpass: three pages, for page flipping (tools/patch_m5gfx.py)"
    if new in text:
        continue
    # Whatever count it asks for (1 upstream; 2 or another form in some copies), and its comment.
    patched = re.sub(r"dpi_config\.num_fbs = \d+;[^\n]*", new, text, count=1)
    if patched != text:
        open(inl, "w", encoding="utf-8").write(patched)
        print("patch_m5gfx: three DPI framebuffer pages in", os.path.relpath(inl, root))
