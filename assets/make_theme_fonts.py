#!/usr/bin/env python3
"""third_party/theme-titles/*.ttf: the title faces of the themes (src/ui/looks.h), one for each family below, from the
variable fonts of github.com/google/fonts (SIL OFL 1.1). Each is one weight, Latin / Greek / Cyrillic only, without
hinting, its capitals as high as V7 Title's (0.72 em) and its line the same, so a title stands in the same place in every
theme; pair distances as an old-style kern table (libcross2d reads FT_Get_Kerning). Renamed, as they are changed: no
reserved font name stays in them. Needs fontTools (toolchain/fonttools). The same input gives the same bytes.
Usage: make_theme_fonts.py <folder of the variable fonts> <out folder>"""
import os
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(REPO, 'toolchain', 'fonttools'))
from fontTools import subset  # noqa: E402
from fontTools.ttLib import TTFont, newTable  # noqa: E402
from fontTools.ttLib.tables._k_e_r_n import KernTable_format_0  # noqa: E402
from fontTools.varLib.instancer import instantiateVariableFont  # noqa: E402

# out file, name, source, where on its axes, letter distance (em)
FACES = [
    ('V7Velvet-Bold.ttf', 'V7 Velvet', 'playfair.ttf', {'wght': 700}, 0),
]
KEEP = [c for a, b in ((0x20, 0x24F), (0x2B0, 0x2FF), (0x370, 0x3FF), (0x400, 0x52F), (0x1E00, 0x1EFF), (0x2010, 0x2044),
                       (0x20A0, 0x20BF), (0x2100, 0x214F), (0x2190, 0x2193), (0x2212, 0x2212)) for c in range(a, b + 1)]
CAPITALS = 0.72                     # V7 Title's, of the em
ASCENT, DESCENT = 1.066, -0.3


def pair_distances(font):
    cmap = set(font.getBestCmap().values())
    pairs = {}
    if 'GPOS' not in font:
        return pairs
    for lookup in font['GPOS'].table.LookupList.Lookup:
        for st in lookup.SubTable:
            st = getattr(st, 'ExtSubTable', st)
            if st.LookupType != 2:
                continue
            first = list(st.Coverage.glyphs)
            if st.Format == 1:
                for g, ps in zip(first, st.PairSet):
                    for r in ps.PairValueRecord:
                        pairs.setdefault((g, r.SecondGlyph), getattr(r.Value1, 'XAdvance', 0) if r.Value1 else 0)
            else:
                by2 = {}
                for g in font.getGlyphOrder():
                    by2.setdefault(st.ClassDef2.classDefs.get(g, 0), []).append(g)
                for g in first:
                    rec = st.Class1Record[st.ClassDef1.classDefs.get(g, 0)].Class2Record
                    for c2, r in enumerate(rec):
                        for h in by2.get(c2, []):
                            pairs.setdefault((g, h), getattr(r.Value1, 'XAdvance', 0) if r.Value1 else 0)
    return {k: v for k, v in pairs.items() if v and k[0] in cmap and k[1] in cmap}


def make(source, name, at, distance, out):
    font = instantiateVariableFont(TTFont(source, recalcTimestamp=False), at)
    opt = subset.Options()
    opt.layout_features = ['kern']
    opt.hinting = False
    opt.name_IDs = ['*']
    s = subset.Subsetter(opt)
    s.populate(unicodes=KEEP)
    s.subset(font)
    capitals = font['OS/2'].sCapHeight
    pairs = pair_distances(font)
    for tag in ('GPOS', 'GSUB', 'GDEF', 'STAT', 'HVAR', 'MVAR', 'avar', 'meta', 'DSIG'):
        if tag in font:
            del font[tag]
    # the capitals first (the letters of the menus' languages), then the widest distances: the format holds 10920 pairs
    kept = sorted(pairs, key=lambda k: (-abs(pairs[k]), k))[:10000]
    if kept:
        t = KernTable_format_0(apple=False)
        t.version, t.coverage, t.format = 0, 1, 0
        t.kernTable = {k: pairs[k] for k in kept}
        font['kern'] = newTable('kern')
        font['kern'].version, font['kern'].kernTables = 0, [t]
    em = font['head'].unitsPerEm = round(capitals / CAPITALS)       # a larger em: the same outlines, smaller
    move = round(em * distance)
    for g, (w, left) in font['hmtx'].metrics.items():
        if w > 0:
            font['hmtx'].metrics[g] = (w + move, left)
    font['hhea'].ascent, font['hhea'].descent, font['hhea'].lineGap = round(em * ASCENT), round(em * DESCENT), 0
    font['OS/2'].sTypoAscender, font['OS/2'].sTypoDescender, font['OS/2'].sTypoLineGap = round(em * ASCENT), round(em * DESCENT), 0
    font['OS/2'].usWinAscent, font['OS/2'].usWinDescent = round(em * ASCENT), round(em * -DESCENT)
    plain = name.replace(' ', '')
    font['name'].names = [r for r in font['name'].names if r.nameID in (0, 1, 2, 3, 4, 5, 6, 13, 14)]
    for r in font['name'].names:
        if r.nameID in (1, 3, 4, 6):
            r.string = {1: name, 3: plain, 4: name, 6: plain}[r.nameID]
    font.save(out, reorderTables=True)
    return len(font.getBestCmap()), len(pairs)


if __name__ == '__main__':
    only = sys.argv[3:]
    for file, name, source, at, distance in FACES:
        if only and file not in only:
            continue
        n, pairs = make(os.path.join(sys.argv[1], source), name, at, distance, os.path.join(sys.argv[2], file))
        print(file, n, 'characters', pairs, 'pairs', os.path.getsize(os.path.join(sys.argv[2], file)), 'bytes')
