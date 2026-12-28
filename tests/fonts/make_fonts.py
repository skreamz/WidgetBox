#!/usr/bin/env python3
"""Makes hand-colr0.ttf and hand-cbdt.ttf from the two noto_handwriting fonts beside this script.

Needs fontTools (4.69 made the committed files). Nothing runs it in a build or a test.
"""
import os
import struct
import zlib

from fontTools.colorLib.builder import buildCOLR
from fontTools.ttLib import TTFont, newTable
from fontTools.ttLib.tables import otTables
from fontTools.ttLib.tables.BitmapGlyphMetrics import SmallGlyphMetrics
from fontTools.ttLib.tables.C_B_D_T_ import cbdt_bitmap_format_17
from fontTools.ttLib.tables.E_B_L_C_ import SbitLineMetrics, Strike, eblc_index_sub_table_1

HERE = os.path.dirname(os.path.abspath(__file__))
HAND = "uni270D"


def path(name):
    return os.path.join(HERE, name)


def rename(font, name):
    for record in font["name"].names:
        if record.nameID in (1, 3, 4, 6):
            record.string = name


def save(font, name):
    rename(font, name)
    font["head"].modified = font["head"].created
    font.recalcTimestamp = False
    font.save(path(name + ".ttf"))


def colr0():
    """The hand's layers in one colour each: a gradient becomes its first colour."""
    font = TTFont(path("noto_handwriting-glyf_colr_1.ttf"))
    table = font["COLR"].table
    layers = []
    for record in table.BaseGlyphList.BaseGlyphPaintRecord:
        if record.BaseGlyph != HAND:
            continue
        paint = record.Paint
        for layer in table.LayerList.Paint[paint.FirstLayerIndex:paint.FirstLayerIndex + paint.NumLayers]:
            fill = layer.Paint
            while fill.Format not in (otTables.PaintFormat.PaintSolid, otTables.PaintFormat.PaintLinearGradient,
                                      otTables.PaintFormat.PaintRadialGradient):
                fill = fill.Paint
            if fill.Format == otTables.PaintFormat.PaintSolid:
                if fill.Alpha < 1:  # version 0 has no opacity but the palette's
                    continue
                layers.append((layer.Glyph, fill.PaletteIndex))
            else:
                layers.append((layer.Glyph, fill.ColorLine.ColorStop[0].PaletteIndex))
    font["COLR"] = buildCOLR({HAND: layers}, version=0)
    del font["GSUB"]
    # A letter without colour: the outline of one of the layers.
    for cmap in font["cmap"].tables:
        cmap.cmap[ord("A")] = "glyph00015"
    save(font, "hand-colr0")


def png(side, rows):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    raw = b"".join(b"\0" + row for row in rows)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", side, side, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def flat(side, rgb):
    return png(side, [bytes(rgb + (255,)) * side] * side)


def checks(side):
    """Black and white pixels in turn."""
    pair = [bytes((v, v, v, 255)) for v in (0, 255)]
    return png(side, [b"".join(pair[(x + y) % 2] for x in range(side)) for y in range(side)])


def strike(ppem, images):
    """images: glyph name -> (PNG, side in px, left, top)."""
    s = Strike()
    size = s.bitmapSizeTable
    size.colorRef, size.ppemX, size.ppemY, size.bitDepth, size.flags = 0, ppem, ppem, 32, 1
    for direction in ("hori", "vert"):
        line = SbitLineMetrics()
        line.ascender, line.descender, line.widthMax = round(ppem * 950 / 1024), round(-ppem * 250 / 1024), 128
        for field in ("caretSlopeNumerator", "caretSlopeDenominator", "caretOffset", "minOriginSB", "minAdvanceSB",
                      "maxBeforeBL", "minAfterBL", "pad1", "pad2"):
            setattr(line, field, 0)
        setattr(size, direction, line)
    glyphs = {}
    for name, (data, side, left, top) in images.items():
        glyph = cbdt_bitmap_format_17(b"", None)
        glyph.metrics = SmallGlyphMetrics()
        glyph.metrics.height = glyph.metrics.width = side
        glyph.metrics.BearingX, glyph.metrics.BearingY = left, top
        glyph.metrics.Advance = min(255, round(ppem * 1275 / 1024))
        glyph.imageData = data
        glyphs[name] = glyph
    index = eblc_index_sub_table_1(b"", None)
    index.indexFormat, index.imageFormat, index.names = 1, 17, list(images)
    s.indexSubTables = [index]
    return s, glyphs


def cbdt():
    """The hand of the sbix font as CBDT, and two made glyphs: checks in U+270A, and in U+270C a square
    whose colour tells the strike: blue in the small one, red in the large one."""
    font = TTFont(path("noto_handwriting-sbix.ttf"))
    hand = font["sbix"].strikes[109].glyphs[HAND]
    big, small = (229, 57, 53), (30, 136, 229)
    strikes = [
        strike(40, {"u1F3FC": (flat(40, small), 40, 2, 32)}),
        strike(109, {"u1F3FB": (checks(128), 128, 4, 101), "u1F3FC": (flat(108, big), 108, 5, 87),
                     HAND: (hand.imageData, 128, hand.originOffsetX, 128 + hand.originOffsetY)}),
    ]
    font["CBLC"], font["CBDT"] = newTable("CBLC"), newTable("CBDT")
    font["CBLC"].version = font["CBDT"].version = 3.0
    font["CBLC"].strikes = [s for s, _ in strikes]
    font["CBDT"].strikeData = [g for _, g in strikes]
    # As in Noto Color Emoji, there are no outlines at all.
    for tag in ("sbix", "GSUB", "glyf", "loca"):
        del font[tag]
    # The skin tones' glyphs are free without the substitutions.
    for name in ("u1F3FB", "u1F3FC"):
        font["hmtx"].metrics[name] = font["hmtx"].metrics[HAND]
    for table in font["cmap"].tables:
        table.cmap = {0x20: "space", 0x270A: "u1F3FB", 0x270C: "u1F3FC", 0x270D: HAND}
    save(font, "hand-cbdt")


if __name__ == "__main__":
    colr0()
    cbdt()
