#!/usr/bin/env python3
"""V7 Player's Patreon page pictures: the page banner and the pictures of the 1.1.0 and 1.1.1 posts.

Usage: make_patreon_page_graphics.py <art dir> <new output folder> [docs/screenshots/1.2.0: the 1.2.0 post too]

<art dir>: build/marketing-motion/art (film stills from Sintel, Tears of Steel and Big Buck Bunny, Blender
Foundation, CC BY 3.0; see motion-demo/README.md). The app's own screens come from docs/screenshots/1.0.0, only those
without third-party artwork (video_enhancement, appearance, source_types).

Writes:
  patreon-banner-3200x800.png, patreon-banner-1600x400.png
    The page's cover photo. The words are centred, because Patreon crops the sides on phones.
  github-banner-holiday.png, github-banner.png
    2400 x 750, the README's banner (docs/screenshots/1.0.0/banner.png) with and without the Holiday Launch Price;
    the plain one replaces build/holiday-2026/original/banner.png for January 1.
  patreon-post-1.1.0.png, patreon-post-1.1.1.png
    1920 x 1080 post pictures. What matters sits in the centre 1080 x 1080, because Patreon's thumbnails are square
    crops of the centre.
Needs Pillow and NumPy; palette, fonts and icons come from make_launch_graphics.py."""
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import make_launch_graphics as g  # noqa: E402
from PIL import Image, ImageDraw, ImageFilter, ImageEnhance  # noqa: E402

FAINT = (118, 123, 131)
GOLD_LINE = (184, 145, 63)
ART = ''
CREDIT = ('Films: Sintel, Tears of Steel, Big Buck Bunny © Blender Foundation · CC BY 3.0 · '
          'V7 Player is not affiliated with the Blender Foundation or Sony')


def art(name):
    return Image.open(os.path.join(ART, name)).convert('RGB')


def screen(name):
    return Image.open(os.path.join(g.SHOTS, name)).convert('RGB')


def cover_fit(im, w, h, focus=(0.5, 0.5)):
    s = max(w / im.width, h / im.height)
    im = im.resize((max(w, round(im.width * s)), max(h, round(im.height * s))), Image.LANCZOS)
    x = int((im.width - w) * focus[0])
    y = int((im.height - h) * focus[1])
    return im.crop((x, y, x + w, y + h))


def perspective_coeffs(dst, src):
    """coefficients for Image.transform(PERSPECTIVE): maps output points dst to input points src"""
    m = []
    for (x, y), (u, v) in zip(dst, src):
        m.append([x, y, 1, 0, 0, 0, -u * x, -u * y])
        m.append([0, 0, 0, x, y, 1, -v * x, -v * y])
    a = np.array(m, dtype=np.float64)
    b = np.array([c for p in src for c in p], dtype=np.float64)
    return np.linalg.solve(a, b).tolist()


def panel(canvas, im, quad, shade, radius=18, border=(70, 74, 82), ss=2):
    """draws im into the quadrilateral quad (tl, tr, br, bl) of canvas, darkened by shade (0..1)"""
    xs = [p[0] for p in quad]
    ys = [p[1] for p in quad]
    x0, y0, x1, y1 = int(min(xs)) - 2, int(min(ys)) - 2, int(max(xs)) + 2, int(max(ys)) + 2
    w, h = x1 - x0, y1 - y0
    local = [((px - x0) * ss, (py - y0) * ss) for px, py in quad]
    # the picture with rounded corners and a thin frame, before warping
    pw, ph = 1600, 900
    pic = cover_fit(im, pw, ph)
    pic = ImageEnhance.Brightness(pic).enhance(1 - shade)
    mask = Image.new('L', (pw, ph), 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, pw - 1, ph - 1), radius * 3, fill=255)
    fr = ImageDraw.Draw(pic)
    fr.rounded_rectangle((0, 0, pw - 1, ph - 1), radius * 3, outline=border, width=6)
    src = [(0, 0), (pw, 0), (pw, ph), (0, ph)]
    c = perspective_coeffs(local, src)
    warped = pic.transform((w * ss, h * ss), Image.PERSPECTIVE, c, Image.BICUBIC)
    wmask = mask.transform((w * ss, h * ss), Image.PERSPECTIVE, c, Image.BICUBIC)
    warped = warped.resize((w, h), Image.LANCZOS)
    wmask = wmask.resize((w, h), Image.LANCZOS)
    # a soft shadow under the panel
    sh = Image.new('L', canvas.size, 0)
    sh.paste(wmask.filter(ImageFilter.GaussianBlur(4)), (x0 + 10, y0 + 24))
    sh = sh.filter(ImageFilter.GaussianBlur(30)).point(lambda v: v * 7 // 10)
    canvas.paste(Image.new('RGB', canvas.size, (0, 0, 0)), (0, 0), sh)
    canvas.paste(warped, (x0, y0), wmask)


def glow(canvas, centre, radius, colour, strength):
    w, h = canvas.size
    m = Image.new('L', (w, h), 0)
    cx, cy = centre
    rx, ry = radius
    ImageDraw.Draw(m).ellipse((cx - rx, cy - ry, cx + rx, cy + ry), fill=int(255 * strength))
    m = m.filter(ImageFilter.GaussianBlur(max(rx, ry) // 2))
    canvas.paste(Image.new('RGB', (w, h), colour), (0, 0), m)


def centred_text(im, d, y, text, fnt, colour):
    x = (im.width - d.textlength(text, font=fnt)) / 2
    if colour == 'silver':
        g.gradient_text(im, (x, y), text, fnt, g.SILVER)
    elif colour == 'gold':
        g.gradient_text(im, (x, y), text, fnt, g.GOLD)
    else:
        d.text((x, y), text, font=fnt, fill=colour)
    return x


def tracked_centre(d, w, y, text, fnt, fill, spacing):
    tw = sum(d.textlength(ch, font=fnt) + spacing for ch in text) - spacing
    x = (w - tw) / 2
    for ch in text:
        d.text((x, y), ch, font=fnt, fill=fill)
        x += d.textlength(ch, font=fnt) + spacing


def pill_centre(d, w, y, text, fnt, gold=True, pad=34):
    tw = d.textlength(text, font=fnt)
    hh = fnt.size + 30
    x = (w - tw - 2 * pad) / 2
    d.rounded_rectangle((x, y, x + tw + 2 * pad, y + hh), hh // 2, fill=(30, 25, 15) if gold else (22, 24, 28),
                        outline=g.GOLD[1] if gold else (90, 94, 102), width=3)
    d.text((x + pad, y + 13), text, font=fnt, fill=g.GOLD[0] if gold else g.TEXT)


def dots_line(d, w, y, items, fnt, colour, dot_colour):
    sep = '   ·   '
    total = sum(d.textlength(t, font=fnt) for t in items) + d.textlength(sep, font=fnt) * (len(items) - 1)
    x = (w - total) / 2
    for i, t in enumerate(items):
        d.text((x, y), t, font=fnt, fill=colour)
        x += d.textlength(t, font=fnt)
        if i < len(items) - 1:
            d.text((x, y), sep, font=fnt, fill=dot_colour)
            x += d.textlength(sep, font=fnt)


def wall(im, pictures, side, x_outer, x_inner, h_outer, h_inner, cy, gap):
    """panels receding from the edge towards the centre (side -1: the left wall, +1: the right wall)"""
    n = len(pictures)
    span = abs(x_inner - x_outer)
    widths = [0.78 ** i for i in range(n)]
    k = (span - gap * (n - 1)) / sum(widths)
    widths = [wd * k for wd in widths]

    def height(x):
        t = abs(x - x_outer) / span
        return h_outer + (h_inner - h_outer) * t
    d = 0.0
    for i, (pic, shade) in enumerate(pictures):
        o, inn = x_outer - side * d, x_outer - side * (d + widths[i])   # the panel's outer and inner edges
        ho, hi = height(o), height(inn)
        if side < 0:
            quad = [(o, cy - ho / 2), (inn, cy - hi / 2), (inn, cy + hi / 2), (o, cy + ho / 2)]
        else:
            quad = [(inn, cy - hi / 2), (o, cy - ho / 2), (o, cy + ho / 2), (inn, cy + hi / 2)]
        panel(im, pic, quad, shade)
        d += widths[i] + gap


def vignette(im, strength=0.75):
    w, h = im.size
    m = Image.new('L', (w, h), 0)
    d = ImageDraw.Draw(m)
    d.rectangle((0, 0, w, h), fill=int(255 * strength))
    d.ellipse((-w * 0.15, -h * 0.6, w * 1.15, h * 1.6), fill=0)
    m = m.filter(ImageFilter.GaussianBlur(h // 4))
    im.paste(Image.new('RGB', (w, h), g.BG), (0, 0), m)


def centre_shade(im, x0, x1, strength=235):
    """darkens the middle, where the words go, fading out to both sides"""
    w, h = im.size
    m = Image.new('L', (w, h), 0)
    ImageDraw.Draw(m).rectangle((x0, 0, x1, h), fill=strength)
    m = m.filter(ImageFilter.GaussianBlur((x1 - x0) // 5))
    im.paste(Image.new('RGB', (w, h), g.BG), (0, 0), m)


def load_monogram(out):
    import make_store_logo
    work = os.path.join(out, '.monogram')
    os.makedirs(work, exist_ok=True)
    mark, mask = make_store_logo.monogram(work)
    for n in os.listdir(work):
        os.remove(os.path.join(work, n))
    os.rmdir(work)
    return mark, mask


def dark_stage(w, h, warm_x=0.5):
    im = Image.new('RGB', (w, h), (4, 4, 6))
    glow(im, (int(w * warm_x), h // 2), (int(w * 0.42), int(h * 0.5)), (24, 20, 13), 0.8)
    glow(im, (int(w * 0.25), h // 2), (int(w * 0.12), int(h * 0.34)), (60, 63, 70), 0.16)
    rng = np.random.default_rng(7)
    a = np.asarray(im).astype(np.float32) + rng.normal(0, 0.8, (h, w, 1))
    return Image.fromarray(np.clip(a, 0, 255).astype(np.uint8))


def tracked_text(d, xy, text, fnt, fill, sp, dot=None):
    x, y = xy
    for ch in text:
        d.text((x, y), ch, font=fnt, fill=dot if (dot and ch == '·') else fill)
        x += d.textlength(ch, font=fnt) + sp
    return x


def tracked_width(d, text, fnt, sp):
    return sum(d.textlength(ch, font=fnt) + sp for ch in text) - sp


def github_banner(out, mark, mask, holiday):
    """what it is, what it plays, what it costs: one look"""
    w, h = 3200, 1000
    im = dark_stage(w, h)
    d = ImageDraw.Draw(im)
    kick_f = g.font('semibold', 40)
    title_f = g.font('display', 230)
    line_f = g.font('medium', 66)
    caps_f = g.font('semibold', 40)
    pill_f = g.font('semibold', 48)
    kick = 'STREMIO & IPTV PLAYER FOR JAILBROKEN PS4'
    line = 'Your Stremio add-ons and IPTV channels, on your TV'
    caps = '4K HDR  ·  DOLBY & DTS  ·  TORRENTS  ·  OFFLINE DOWNLOADS'
    if holiday:
        pills = [('Lite: free', False), ('Premium: $4.99 through December 31', True)]
    else:
        pills = [('Lite: free', False), ('Premium: 60 FPS Motion Smoothing', True)]
    pad, ph, pgap = 34, pill_f.size + 34, 22
    pills_w = sum(d.textlength(t, font=pill_f) + 2 * pad for t, _ in pills) + pgap * (len(pills) - 1)
    text_w = max(tracked_width(d, kick, kick_f, 7), d.textlength('V7 Player', font=title_f),
                 d.textlength(line, font=line_f), tracked_width(d, caps, caps_f, 4), pills_w)
    mh = 300
    mw = round(mark.width * mh / mark.height)
    gap = 80
    total = mw + gap + 3 + gap + text_w
    x0 = (w - total) / 2
    cy = h // 2
    m = mark.resize((mw, mh), Image.LANCZOS)
    k = mask.resize((mw, mh), Image.LANCZOS)
    sh = Image.new('L', (w, h), 0)
    sh.paste(k, (int(x0), cy - mh // 2 + 16))
    sh = sh.filter(ImageFilter.GaussianBlur(20)).point(lambda v: v // 2)
    im.paste(Image.new('RGB', (w, h), (0, 0, 0)), (0, 0), sh)
    im.paste(m, (int(x0), cy - mh // 2), k)
    rx = int(x0 + mw + gap)
    for y in range(cy - 290, cy + 290):
        t = 1 - abs(y - cy) / 290
        c = tuple(int(8 + (v - 8) * min(1.0, 1.25 * t ** 0.5)) for v in g.GOLD[1])
        d.line((rx, y, rx + 2, y), fill=c)
    tx = rx + 3 + gap
    block = 488 + ph + (66 if holiday else 0)
    top = cy - block // 2 - 6
    tracked_text(d, (tx, top), kick, kick_f, g.GOLD[0], 7)
    g.gradient_text(im, (tx - 8, top + 30), 'V7 Player', title_f, g.SILVER)
    d.text((tx, top + 288), line, font=line_f, fill=(222, 225, 230))
    tracked_text(d, (tx, top + 392), caps, caps_f, (176, 181, 189), 4, dot=(120, 100, 60))
    x, y = tx, top + 488
    for t, gold in pills:
        tw = d.textlength(t, font=pill_f)
        d.rounded_rectangle((x, y, x + tw + 2 * pad, y + ph), ph // 2, fill=(30, 25, 15) if gold else (20, 22, 26),
                            outline=g.GOLD[1] if gold else (96, 100, 108), width=3)
        d.text((x + pad, y + 16), t, font=pill_f, fill=g.GOLD[0] if gold else g.TEXT)
        x += tw + 2 * pad + pgap
    if holiday:
        f = g.font('medium', 36)
        d.text((tx + 4, y + ph + 22), 'Christmas & New Year special · $9.99 from January 1, 2027', font=f,
               fill=g.MUTED)
    name = 'github-banner-holiday.png' if holiday else 'github-banner.png'
    im.resize((2400, 750), Image.LANCZOS).save(os.path.join(out, name), optimize=True)


def banner(out):
    """plain and calm: the monogram, a gold rule, the name, one line of what it does; no photos"""
    import make_store_logo
    w, h = 3200, 800
    work = os.path.join(out, '.monogram')
    os.makedirs(work, exist_ok=True)
    mark, mask = make_store_logo.monogram(work)
    for n in os.listdir(work):
        os.remove(os.path.join(work, n))
    os.rmdir(work)
    im = Image.new('RGB', (w, h), (7, 8, 10))
    glow(im, (w // 2, h // 2), (1500, 420), (44, 36, 22), 0.9)
    glow(im, (w // 2 - 560, h // 2), (420, 300), (80, 84, 92), 0.35)
    # fine grain, so the dark gradients do not band
    rng = np.random.default_rng(7)
    a = np.asarray(im).astype(np.float32) + rng.normal(0, 1.1, (h, w, 1))
    im = Image.fromarray(np.clip(a, 0, 255).astype(np.uint8))
    d = ImageDraw.Draw(im)
    # the lockup: monogram | rule | words, centred as a whole
    mh = 250
    mw = round(mark.width * mh / mark.height)
    m = mark.resize((mw, mh), Image.LANCZOS)
    k = mask.resize((mw, mh), Image.LANCZOS)
    title_f = g.font('display', 190)
    tag_f = g.font('medium', 44)
    caps_f = g.font('semibold', 25)
    caps = 'STREMIO  ·  IPTV  ·  4K HDR  ·  DOLBY & DTS  ·  60 FPS PREMIUM'
    sp = 5
    caps_w = sum(d.textlength(ch, font=caps_f) + sp for ch in caps) - sp
    text_w = max(d.textlength('V7 Player', font=title_f), d.textlength('Your PS4’s home cinema', font=tag_f), caps_w)
    gap = 90
    total = mw + gap + 2 + gap + text_w
    x0 = (w - total) / 2
    cy = h // 2
    sh = Image.new('L', (w, h), 0)
    sh.paste(k, (int(x0), cy - mh // 2 + 14))
    sh = sh.filter(ImageFilter.GaussianBlur(18)).point(lambda v: v // 2)
    im.paste(Image.new('RGB', (w, h), (0, 0, 0)), (0, 0), sh)
    im.paste(m, (int(x0), cy - mh // 2), k)
    rx = int(x0 + mw + gap)
    for y in range(cy - 170, cy + 170):
        t = 1 - abs(y - cy) / 170
        c = tuple(int(8 + (v - 8) * min(1.0, 1.25 * t ** 0.5)) for v in g.GOLD[1])
        d.line((rx, y, rx + 2, y), fill=c)
    tx = rx + 2 + gap
    g.gradient_text(im, (tx - 6, cy - 178), 'V7 Player', title_f, g.SILVER)
    d.text((tx, cy + 40), 'Your PS4’s home cinema', font=tag_f, fill=(214, 218, 224))
    x = tx
    for ch in caps:
        d.text((x, cy + 132), ch, font=caps_f, fill=g.GOLD[0] if ch not in '·' else (120, 100, 60))
        x += d.textlength(ch, font=caps_f) + sp
    im.save(os.path.join(out, 'patreon-banner-3200x800.png'), optimize=True)
    im.resize((1600, 400), Image.LANCZOS).save(os.path.join(out, 'patreon-banner-1600x400.png'), optimize=True)


def post_base(still, focus=(0.5, 0.5), dim=0.38):
    w, h = 1920, 1080
    bg = cover_fit(still, w, h, focus)
    bg = ImageEnhance.Brightness(bg).enhance(dim)
    im = Image.blend(Image.new('RGB', (w, h), g.BG), bg, 1.0)
    centre_shade(im, 470, 1450, 200)
    vignette(im, 0.6)
    return im


def chip_grid(im, d, y, items, fnt, cols, cw, ch, gap):
    w = im.width
    rows = (len(items) + cols - 1) // cols
    for r in range(rows):
        row = items[r * cols:(r + 1) * cols]
        total = len(row) * cw + (len(row) - 1) * gap
        x = (w - total) / 2
        for title, sub in row:
            box = (x, y, x + cw, y + ch)
            d.rounded_rectangle(box, 22, fill=(16, 17, 21), outline=(70, 60, 38), width=2)
            tf = g.font('semibold', fnt)
            d.text((x + (cw - d.textlength(title, font=tf)) / 2, y + 22), title, font=tf, fill=g.GOLD[0])
            sf = g.font('medium', fnt - 10)
            d.text((x + (cw - d.textlength(sub, font=sf)) / 2, y + 22 + fnt + 12), sub, font=sf, fill=g.TEXT)
            x += cw + gap
        y += ch + gap


def post_110(out):
    im = post_base(art('sintel-city.png'), (0.5, 0.4), 0.42)
    glow(im, (960, 300), (520, 260), (110, 88, 40), 0.30)
    d = ImageDraw.Draw(im)
    w = im.width
    tracked_centre(d, w, 92, 'V7 PLAYER', g.font('semibold', 34), g.GOLD[0], 12)
    centred_text(im, d, 132, '1.1', g.font('display', 330), 'gold')
    centred_text(im, d, 420, 'The biggest update yet', g.font('semibold', 64), g.TEXT)
    items = [('4K UHD', 'full resolution'), ('HDR10 · HLG', 'automatic'), ('Dolby · DTS', 'TrueHD, DTS-HD MA'),
             ('Stremio', 'your add-ons, synced'), ('SMB shares', 'PC and NAS'), ('7 languages', '5 of them new')]
    chip_grid(im, d, 540, items, 34, 3, 330, 118, 22)
    pill_centre(d, w, 852, 'Premium: Motion Smoothing for 1080p on every console that passes the check',
                g.font('semibold', 28))
    f = g.font('medium', 18)
    t = 'Sintel © Blender Foundation · durian.blender.org · CC BY 3.0'
    d.text((w - 30 - d.textlength(t, font=f), 1080 - 40), t, font=f, fill=FAINT)
    im.save(os.path.join(out, 'patreon-post-1.1.0.png'), optimize=True)


def post_111(out):
    im = post_base(art('tos-bridge.png'), (0.55, 0.5), 0.36)
    glow(im, (960, 380), (480, 300), (60, 90, 70), 0.20)
    d = ImageDraw.Draw(im)
    w = im.width
    tracked_centre(d, w, 92, 'V7 PLAYER LITE & PREMIUM', g.font('semibold', 34), g.GOLD[0], 10)
    centred_text(im, d, 132, '1.1.1', g.font('display', 300), 'silver')
    centred_text(im, d, 400, 'Starts on every PS4', g.font('semibold', 72), g.TEXT)
    # three consoles, each with a check
    names = ['PS4', 'PS4 Slim', 'PS4 Pro']
    cw, gap, y = 300, 28, 540
    x = (w - (len(names) * cw + (len(names) - 1) * gap)) / 2
    for n in names:
        d.rounded_rectangle((x, y, x + cw, y + 130), 24, fill=(16, 17, 21), outline=(70, 60, 38), width=2)
        cx = x + 60
        d.ellipse((cx - 30, y + 35, cx + 30, y + 95), fill=(30, 25, 15), outline=g.GOLD[1], width=3)
        g.check(d, int(cx - 15), y + 52, 30, g.GOLD[0])
        f = g.font('semibold', 40)
        d.text((x + 108, y + 40), n, font=f, fill=g.TEXT)
        x += cw + gap
    centred_text(im, d, 712, 'Whatever the system software', g.font('medium', 36), g.TEXT)
    pill_centre(d, w, 800, 'Install over 1.1.0: your sources and settings stay', g.font('semibold', 30))
    f = g.font('medium', 18)
    t = 'Tears of Steel © Blender Foundation · mango.blender.org · CC BY 3.0'
    d.text((w - 30 - d.textlength(t, font=f), 1080 - 40), t, font=f, fill=FAINT)
    im.save(os.path.join(out, 'patreon-post-1.1.1.png'), optimize=True)


def post_120(out, screens):
    """the 1.2.0 post: three real screens of the new interface, the middle one in front"""
    im = dark_stage(1920, 1080)
    left, right, front = (Image.open(os.path.join(screens, n + '.jpg')).convert('RGB') for n in ('livetv', 'sources', 'player'))
    panel(im, left, [(40, 452), (800, 512), (800, 916), (40, 976)], 0.30)
    panel(im, right, [(1120, 512), (1880, 452), (1880, 976), (1120, 916)], 0.30)
    panel(im, front, [(500, 430), (1420, 430), (1420, 947), (500, 947)], 0.0)
    d = ImageDraw.Draw(im)
    w = im.width
    tracked_centre(d, w, 64, 'V7 PLAYER LITE & PREMIUM', g.font('semibold', 30), g.GOLD[0], 10)
    centred_text(im, d, 84, '1.2', g.font('display', 230), 'gold')
    centred_text(im, d, 322, 'A completely new look for Stremio and IPTV', g.font('semibold', 50), g.TEXT)
    pill_centre(d, w, 978, 'Free update · new interface, themes, faster starts, downloads from direct links', g.font('semibold', 27))
    f = g.font('medium', 16)
    t = 'Tears of Steel © Blender Foundation · mango.blender.org · CC BY 3.0'
    d.text((w - 24 - d.textlength(t, font=f), 1080 - 30), t, font=f, fill=FAINT)
    im.save(os.path.join(out, 'patreon-post-1.2.0.png'), optimize=True)


def main():
    global ART
    ART, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    banner(out)
    mark, mask = load_monogram(out)
    github_banner(out, mark, mask, True)
    github_banner(out, mark, mask, False)
    post_110(out)
    post_111(out)
    if len(sys.argv) > 3:
        post_120(out, sys.argv[3])
    for n in sorted(os.listdir(out)):
        print(n)


if __name__ == '__main__':
    main()
