# Proof for stage 3: draws one frame of the 3D view sharp, from the list the runner's view listener
# wrote (corprun --view-log), and puts it beside the game's own picture of the same moment.
#   python view_draw.py view.txt FRAME game-picture.bmp out.png [scale 10]
import sys
from PIL import Image, ImageDraw
log, frame, bmp, out = sys.argv[1], int(sys.argv[2]), sys.argv[3], sys.argv[4]
S = int(sys.argv[5]) if len(sys.argv) > 5 else 10
VW, VH, VX, VY = 192, 138, 64, 6
items, bands, pal, on = [], [], [], False
for line in open(log):
    p = line.split()
    if p[0] == 'F':
        on = int(p[1]) == frame
        if on: bands = [tuple(int(v) for v in b.split(':')) for b in p[3:]]
    elif on and p[0] == 'P': pal = [tuple(int(c[i:i + 2], 16) * 255 // 63 for i in (0, 2, 4)) for c in p[1:]]
    elif on and p[0] in 'TL': items.append((p[0], [int(v) for v in p[1:]]))
im = Image.new('RGB', (VW * S, VH * S)); d = ImageDraw.Draw(im)
y = 0
for colour, rows in bands:                       # ceiling and floor bands
    if rows: d.rectangle([0, y * S, VW * S, (y + rows) * S - 1], fill=pal[colour & 15]); y += rows
for kind, v in items:                            # far to near, as the game draws them
    if kind == 'T':
        x1, x2, t1, t2, b1, b2, c = v
        if x1 > x2: x1, x2, t1, t2, b1, b2 = x2, x1, t2, t1, b2, b1
        d.polygon([(x1 * S, t1 * S), ((x2 + 1) * S, t2 * S), ((x2 + 1) * S, (b2 + 1) * S), (x1 * S, (b1 + 1) * S)], fill=pal[c & 15])
    else:
        x, t, b, c = v
        w = max(2, S * 3 // 10)                  # a thin edge line instead of a whole fat pixel
        d.rectangle([x * S + (S - w) // 2, t * S, x * S + (S - w) // 2 + w - 1, (b + 1) * S - 1], fill=pal[c & 15])
game = Image.open(bmp).convert('RGB').crop((VX, VY, VX + VW, VY + VH)).resize((VW * S, VH * S), Image.NEAREST)
sheet = Image.new('RGB', (VW * S * 2 + 20, VH * S), (0, 0, 0))
sheet.paste(game, (0, 0)); sheet.paste(im, (VW * S + 20, 0))
sheet.save(out)
print(len(items), 'things drawn;', out)
