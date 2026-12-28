"""Run the native offscreen renderer without needing a logged-in desktop."""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

from PIL import Image, ImageChops, ImageStat


header = (Path(__file__).resolve().parents[1] / 'ui/bloodui_layout.h').read_text()
exe = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(prefix='bloodsnap-render-') as folder:
    subprocess.run([exe, '--debug-render'], cwd=folder, timeout=45, check=True)
    output = Path(folder) / 'BloodSnap-previews'
    samples = ('launcher', 'launcher-conflicts', 'editor', 'recording', 'workspace', 'settings', 'settings-capture',
                 'settings-ocr', 'settings-shortcuts', 'settings-services', 'settings-appearance', 'annotations',
               'selection', 'detection', 'nested', 'recording-active', 'recording-paused', 'recording-confirm',
               'recording-gif', 'longshot', 'longshot-horizontal')
    assert len(list(output.glob('*.png'))) == 4 * len(samples)
    for name in samples:
        layout = name.split('-')[0]
        if layout == 'selection':
            width, height = 992, 520
            bar_w, bar_h = map(int, re.search(r'editorWidth = (\d+), editorHeight = (\d+)', header).groups())
            slots = [(884, 84+46*i, 42, 42) for i in range(4)] + [(872-bar_w, 405, bar_w, bar_h)]
        elif layout == 'nested':
            width, height = 992, 520
            slots = [(575, 210, 165, 42), (575, 266, 176, 35)]
        elif layout == 'detection':
            width, height = 992, 520
            slots = [(638, 209, 164, 76), (638, 285, 164, 20), (638, 305, 164, 24)]
        elif layout == 'annotations':
            width, height = 740, 380
            slots = [(48, 65, 175, 35), (137, 120, 565, 63), (137, 188, 565, 78), (152, 270, 258, 60)]
        else:
            width, height = map(int, re.search(rf'{layout}Width = (\d+), {layout}Height = (\d+)', header).groups())
            body = re.search(rf'{layout}Slots\[\] = \{{(.*?)\}};', header, re.S).group(1)
            slots = [tuple(map(int, row)) for row in re.findall(r'\{(\d+), (\d+), (\d+), (\d+)\}', body)]
            assert len(slots) == {'launcher': 12, 'editor': 20, 'recording': 22, 'longshot': 10, 'workspace': 5, 'settings': 3}[layout]
        if layout == 'recording':
            # Apply the same conditional visibility as the live bar and check
            # the resulting visible rectangles, including shifted neighbours.
            skipped = {'recording': {6}, 'recording-gif': {4, 5, 6}}.get(name, {19, 21})
            offset, visible = 0, []
            for i, (x, y, w, h) in enumerate(slots):
                if i in skipped:
                    offset += w
                else:
                    visible.append((x-offset, y, w, h))
            width -= offset
            slots = visible
            if name == 'recording-confirm':
                left = (width-320+1)//2
                slots = [(left, 5, 170, 38), (left+170, 5, 66, 38), (left+236, 5, 84, 38)]
        inset = 24 if layout == 'launcher' else 0
        for dpi in (96, 120, 144, 192):
            def px(n):
                return (n * dpi + 48) // 96

            with Image.open(output / f'{name}-{dpi}.png') as png:
                image = png.convert('RGB')
            assert image.size == (px(width), px(height - inset)), (name, dpi, image.size)
            assert max(ImageStat.Stat(image).stddev) > 5, (name, dpi, 'blank canvas')
            if name == 'nested':
                # Only the small card should be bright. Its enclosing window is dimmed.
                assert image.getpixel((px(550), px(255)))[0] < 165, (name, dpi, 'outer window')
                assert image.getpixel((px(580), px(255)))[2] > 240, (name, dpi, 'inner card')
            if name == 'detection':
                # The synthetic background is flat across both cursor axes.
                assert image.getpixel((px(40), px(189))) == image.getpixel((px(40), px(170)))
                assert image.getpixel((px(620), px(24))) == image.getpixel((px(650), px(24)))
            if name == 'launcher-conflicts':
                with Image.open(output / f'launcher-{dpi}.png') as normal:
                    diff = ImageChops.difference(image, normal.convert('RGB'))
            for i, (x, y, w, h) in enumerate(slots):
                rect = (px(x), px(y - inset), px(x + w), px(y + h - inset))
                assert 0 <= rect[0] < rect[2] <= image.width and 0 <= rect[1] < rect[3] <= image.height
                if name == 'launcher-conflicts':
                    assert bool(diff.crop(rect).getbbox()) == (i in (0, 6)), (name, dpi, i)
                if name != 'workspace':
                    # Exclude edge borders, which can mask missing glyphs.
                    pad = px(4)
                    inner = image.crop((rect[0]+pad, rect[1]+pad, rect[2]-pad, rect[3]-pad))
                    assert max(ImageStat.Stat(inner).stddev) > 3, (name, dpi, 'empty slot', i)
        print('PASS', name, '100%, 125%, 150%, 200%')
