#!/usr/bin/env python3
"""third_party/manrope/V7Title-ExtraBold.ttf from Manrope's variable font (github.com/google/fonts, ofl/manrope,
SIL OFL 1.1, no reserved font name): the ExtraBold instance, Latin / Greek / Cyrillic only, set 1.2 % tighter (it is
used from 44 px up) and with its pair distances as an old-style kern table, which is what libcross2d (FT_Get_Kerning)
reads. Renamed, as it is changed. Needs fontTools. Usage: make_title_font.py <Manrope[wght].ttf> <out.ttf>"""
import sys
from fontTools import subset
from fontTools.ttLib import TTFont, newTable
from fontTools.ttLib.tables._k_e_r_n import KernTable_format_0
from fontTools.varLib.instancer import instantiateVariableFont

font = instantiateVariableFont(TTFont(sys.argv[1]), {'wght': 800})
keep = [c for a, b in ((0x20, 0x24F), (0x2B0, 0x2FF), (0x370, 0x3FF), (0x400, 0x52F), (0x1E00, 0x1EFF), (0x2010, 0x2044),
                       (0x20A0, 0x20BF), (0x2100, 0x214F), (0x2190, 0x2193), (0x2212, 0x2212)) for c in range(a, b + 1)]
opt = subset.Options()
opt.layout_features = ['kern']
opt.hinting = False
opt.name_IDs = ['*']
s = subset.Subsetter(opt)
s.populate(unicodes=keep)
s.subset(font)

cmap = {g for g in font.getBestCmap().values()}
pairs = {}
gpos = font['GPOS'].table
for lookup in gpos.LookupList.Lookup:
    for st in lookup.SubTable:
        st = getattr(st, 'ExtSubTable', st)
        if st.LookupType != 2:
            continue
        first = [g for g in st.Coverage.glyphs]
        if st.Format == 1:
            for g, ps in zip(first, st.PairSet):
                for r in ps.PairValueRecord:
                    v = getattr(r.Value1, 'XAdvance', 0) if r.Value1 else 0
                    pairs.setdefault((g, r.SecondGlyph), v)
        else:
            by2 = {}
            for g in font.getGlyphOrder():
                by2.setdefault(st.ClassDef2.classDefs.get(g, 0), []).append(g)
            for g in first:
                rec = st.Class1Record[st.ClassDef1.classDefs.get(g, 0)].Class2Record
                for c2, r in enumerate(rec):
                    v = getattr(r.Value1, 'XAdvance', 0) if r.Value1 else 0
                    for h in by2.get(c2, []):
                        pairs.setdefault((g, h), v)
pairs = {k: v for k, v in pairs.items() if v and k[0] in cmap and k[1] in cmap}
ascii_first = sorted(pairs, key=lambda k: -abs(pairs[k]))[:10000]     # the format holds 10920 pairs
t = KernTable_format_0(apple=False)
t.version, t.coverage, t.format = 0, 1, 0
t.kernTable = {k: pairs[k] for k in ascii_first}
kern = newTable('kern')
kern.version, kern.kernTables = 0, [t]
del font['GPOS']
for tag in ('GSUB', 'GDEF', 'STAT'):
    if tag in font:
        del font[tag]
font['kern'] = kern
tight = round(font['head'].unitsPerEm * 0.012)
for g, (w, l) in font['hmtx'].metrics.items():
    if w > 0:
        font['hmtx'].metrics[g] = (w - tight, l)
for r in font['name'].names:
    if r.nameID in (1, 3, 4, 6, 16):
        r.string = {1: 'V7 Title ExtraBold', 3: 'V7Title-ExtraBold', 4: 'V7 Title ExtraBold', 6: 'V7Title-ExtraBold', 16: 'V7 Title'}[r.nameID]
font.save(sys.argv[2])
print(len(cmap), 'characters', len(pairs), 'pairs', len(t.kernTable), 'kept')
