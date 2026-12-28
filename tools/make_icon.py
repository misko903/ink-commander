"""Draws the icon of the application, two panels and an arrow between them, with lines as thick as in the menu of PocketBook:
assets/icon.bmp, assets/icon_f.bmp and docs/icon.png. Usage: python tools/make_icon.py   (needs Pillow and rsvg-convert)"""
import io
import os
import subprocess

from PIL import Image, ImageOps

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SVG = ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 100"><path d="M43 14H12V86H43M57 14H88V86H57M43 14V34M57 14V34'
       'M43 66V86M57 66V86M20 28H35M20 40H28M20 60H28M20 72H35M65 28H80M72 40H80M72 60H80M65 72H80M33 50H67M56 39L67 50L56 61" '
       'fill="none" stroke="#000" stroke-width="3" stroke-linecap="round" stroke-linejoin="round"/></svg>')
png = subprocess.run(["rsvg-convert", "-w", "100", "-h", "100", "-b", "white"], input=SVG.encode(), check=True, stdout=subprocess.PIPE).stdout
icon = Image.open(io.BytesIO(png)).convert("L")
icon.save(os.path.join(root, "assets/icon.bmp"))
icon.save(os.path.join(root, "docs/icon.png"))
ImageOps.invert(icon).save(os.path.join(root, "assets/icon_f.bmp"))
