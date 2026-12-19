#!/usr/bin/env python3
"""Builds assets/app.ico: an orange rounded tile with a white Bitcoin-style B."""
import os
from PIL import Image, ImageDraw, ImageFont


def rounded_mask(size, radius):
    mask = Image.new('L', (size, size), 0)
    d = ImageDraw.Draw(mask)
    d.rounded_rectangle((0, 0, size - 1, size - 1), radius=radius, fill=255)
    return mask


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    out = os.path.join(root, 'assets', 'app.ico')
    os.makedirs(os.path.dirname(out), exist_ok=True)
    size = 1024
    # Vertical orange gradient tile.
    grad = Image.new('RGB', (size, size))
    top = (250, 160, 42)
    bottom = (225, 92, 12)
    px = grad.load()
    for y in range(size):
        t = y / (size - 1)
        c = tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(3))
        for x in range(size):
            px[x, y] = c
    tile = Image.new('RGBA', (size, size), (0, 0, 0, 0))
    tile.paste(grad, (0, 0), rounded_mask(size, 220))
    d = ImageDraw.Draw(tile)
    # Subtle inner highlight along the top edge.
    d.rounded_rectangle((18, 18, size - 19, size - 19), radius=205, outline=(255, 205, 130, 90), width=10)

    font_path = r'C:\Windows\Fonts\segoeuib.ttf'
    font = ImageFont.truetype(font_path, 720)
    text = 'B'
    bbox = d.textbbox((0, 0), text, font=font)
    tw, th = bbox[2] - bbox[0], bbox[3] - bbox[1]
    tx = (size - tw) // 2 - bbox[0] - 12
    ty = (size - th) // 2 - bbox[1] - 6
    # Bitcoin-style vertical strokes above and below the B.
    stroke_color = (255, 255, 255, 255)
    sx = tx + bbox[0] + int(tw * 0.26)
    d.rounded_rectangle((sx, 126, sx + 54, 250), radius=22, fill=stroke_color)
    d.rounded_rectangle((sx, size - 250, sx + 54, size - 126), radius=22, fill=stroke_color)
    d.text((tx, ty), text, font=font, fill=stroke_color)

    sizes = [16, 20, 24, 32, 40, 48, 64, 128, 256]
    base = tile.resize((256, 256), Image.LANCZOS)
    base.save(out, format='ICO', sizes=[(s, s) for s in sizes])
    print('wrote', out)


if __name__ == '__main__':
    main()
