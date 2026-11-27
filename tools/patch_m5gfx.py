# PlatformIO pre-build script (Overpass): M5GFX asks the P4's DPI driver for two framebuffer
# pages instead of one, for page flipping (lib/overhead_shared/src/screen.h, page mode). Edits
# the downloaded library in .pio/libdeps in place, once; idempotent. Without it the app still
# runs: screen::pagesAvailable() is false and screens push through the canvas as before.
Import("env")  # noqa: F821
import glob
import os

root = env.subst("$PROJECT_LIBDEPS_DIR/$PIOENV")  # noqa: F821
for inl in glob.glob(os.path.join(root, "M5GFX*", "src", "lgfx", "v1", "platforms", "esp32p4", "Panel_DSI.inl")):
    text = open(inl, encoding="utf-8").read()
    old = "dpi_config.num_fbs = 1;"
    if old in text:
        text = text.replace(old, "dpi_config.num_fbs = 2;  // Overpass: two pages, for page flipping (tools/patch_m5gfx.py)")
        open(inl, "w", encoding="utf-8").write(text)
        print("patch_m5gfx: two DPI framebuffer pages in", os.path.relpath(inl, root))
