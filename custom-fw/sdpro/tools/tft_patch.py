# PlatformIO pre-build script: patches the installed TFT_eSPI in place (keep the copies in
# firmware/tools and sdpro/tools identical).
#
# 1. 4-bit smooth fonts. Our VLW fonts (tools/gen_vlw.py, header version 12) keep glyph bitmaps at
#    4 bits per pixel, two pixels per byte, high nibble first, each glyph padded to a whole byte:
#    half the flash of the stock 8-bit VLW. All fonts of this build must be 4-bit: fonts from the
#    file system are not used.
# 2. loadMetrics() did not check its mallocs: on a short heap (a TLS fetch on the other core) a
#    NULL glyph table was written to (StoreProhibited). Now the font is dropped instead (text falls
#    back to the built-in font for that draw) and uasbFontNoMem counts it (/sys.json "fontNoMem").
#
# Each patch is applied once (its new text marks it); a missing anchor fails the build instead of
# shipping garbled text.
Import("env")  # noqa: F821
import os

lib = os.path.join(env.subst("$PROJECT_LIBDEPS_DIR"), env.subst("$PIOENV"), "TFT_eSPI", "Extensions")  # noqa: F821

READ8 = "pixel = pgm_read_byte(gPtr + gBitmap[gNum] + x + gWidth[gNum] * y);"
READ4 = ("{ uint32_t i = x + gWidth[gNum] * y; uint8_t b = pgm_read_byte(gPtr + gBitmap[gNum] + (i >> 1));  // "
         "UASB_VLW4\n          pixel = ((i & 1) ? (b & 0x0F) : (b >> 4)) * 17; }")

MALLOC_END = "    gBitmap   = (uint32_t*)malloc( gFont.gCount * 4); // seek pointer to glyph bitmap in the file\n  }\n"
NOMEM = (MALLOC_END
         + "  if (!gUnicode || !gHeight || !gWidth || !gxAdvance || !gdY || !gdX || !gBitmap) {  // UASB_NOMEM\n"
         + "    uasbFontNoMem++;\n"
         + "    unloadFont();  // frees what was allocated; text uses the built-in font\n"
         + "    return;\n"
         + "  }\n")
METRICS = "void TFT_eSPI::loadMetrics(void)\n{"

PATCHES = {
    "Smooth_font.cpp": [
        ("bitmapPtr += gWidth[gNum] * gHeight[gNum];",
         "bitmapPtr += (gWidth[gNum] * gHeight[gNum] + 1) / 2;  // UASB_VLW4"),
        (READ8, READ4),
        (METRICS, "uint32_t uasbFontNoMem = 0;  // UASB_NOMEM: fonts dropped for lack of RAM\n" + METRICS),
        (MALLOC_END, NOMEM),
    ],
    "Sprite.cpp": [(READ8, READ4)],
}

for name, patches in PATCHES.items():
    path = os.path.join(lib, name)
    src = open(path, encoding="utf-8").read()
    changed = False
    for old, new in patches:
        if new in src:
            continue
        if src.count(old) != 1:
            raise SystemExit("tft_patch.py: anchor not found once in %s: %s" % (path, old.strip()))
        src = src.replace(old, new)
        changed = True
    if changed:
        open(path, "w", encoding="utf-8").write(src)
        print("tft_patch.py: patched", name)
