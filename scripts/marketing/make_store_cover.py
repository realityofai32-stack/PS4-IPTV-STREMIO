#!/usr/bin/env python3
"""V7 Player Lite's cover for the PS4 Homebrew Store that says what the app is: Stremio and IPTV.

Usage: make_store_cover.py <new output folder>

The plain dark cover of make_store_logo.py with the same silver monogram, untouched; the word under it is replaced by
what the app plays. Quiet on purpose: one typeface, silver on near-black, no effects. Writes store-cover-1024.png
and store-cover-512.png. Needs g++, Pillow; fonts: Inter 4.1."""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import make_launch_graphics as g  # noqa: E402
import make_store_logo as logo  # noqa: E402
from PIL import Image, ImageDraw, ImageFilter  # noqa: E402

N = 2048
U = N / 512                                            # the design's unit: one pixel of the 512 cover


def base(mark, mask, width, top):
    im = Image.new('RGB', (N, N), (10, 11, 14))
    light = Image.new('L', (256, 256), 0)
    ImageDraw.Draw(light).ellipse((28, 0, 228, 180), fill=62)
    light = light.filter(ImageFilter.GaussianBlur(44)).resize((N, N), Image.BICUBIC)
    im.paste(Image.new('RGB', (N, N), (70, 78, 92)), (0, 0), light)
    w = round(width * U)
    h = round(mark.height * w / mark.width)
    im.paste(mark.resize((w, h), Image.LANCZOS), ((N - w) // 2, round(top * U)), mask.resize((w, h), Image.LANCZOS))
    return im, (round(top * U) + h) / U


def line(im, text, size, top, space, weight='semibold', color=None, width=None):
    """one centred line with letter spacing, silver unless a colour is given; width: the exact width it fills"""
    f = g.font(weight, round(size * U))
    d = ImageDraw.Draw(im)
    adv = [d.textlength(c, font=f) for c in text]
    sp = space * U if width is None else (width * U - sum(adv)) / (len(text) - 1)
    x, m = (N - sum(adv) - sp * (len(text) - 1)) / 2, Image.new('L', (N, N), 0)
    md, y0 = ImageDraw.Draw(m), f.getbbox('H')[1]
    for c, a in zip(text, adv):
        md.text((x, top * U - y0), c, font=f, fill=255)
        x += a + sp
    b = m.getbbox()
    a, z = color or g.SILVER
    t = Image.linear_gradient('L').resize((b[2] - b[0], b[3] - b[1]))
    ink = Image.new('RGB', (N, N))
    ink.paste(Image.composite(Image.new('RGB', t.size, z), Image.new('RGB', t.size, a), t), b[:2])
    im.paste(ink, (0, 0), m)
    return b[3] / U


def cover(mark, mask):
    """the monogram and one line exactly as wide as it"""
    im, y = base(mark, mask, 424, 98)
    line(im, 'STREMIO & IPTV', 53, y + 48, 0, color=((255, 255, 255), (196, 201, 210)), width=424)
    return im


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    mark, mask = logo.monogram(out)
    for n in ('store_logo_helper.cpp', 'store_logo_helper', 'icon-2048.ppm'):
        os.remove(os.path.join(out, n))
    im = cover(mark, mask)
    for size in (1024, 512):
        im.resize((size, size), Image.LANCZOS).save(os.path.join(out, f'store-cover-{size}.png'), optimize=True)


if __name__ == '__main__':
    main()
