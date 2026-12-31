"""Draws the icon of the application, a window with two panels, the active one with a black head, and an arrow between them,
with lines as thick as in the menu of PocketBook:
assets/icon.bmp, assets/icon_f.bmp and docs/icon.png. Usage: python tools/make_icon.py   (needs Pillow and rsvg-convert)"""
import io
import os
import subprocess

from PIL import Image, ImageOps

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SVG = ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 100">'
       '<g fill="none" stroke="#000" stroke-width="3" stroke-linecap="round" stroke-linejoin="round">'
       '<path d="M50 14V43M50 71V86M9 31H91"/>'
       '<rect x="9" y="14" width="82" height="72" rx="7"/>'
       '<path d="M50 14H16a7 7 0 0 0-7 7V31H50Z" fill="#000"/>'
       '<path d="M19 44H33M19 57H29M19 70H33M81 44H67M81 57H73M81 70H67"/>'
       '<path d="M38 57H63M54 48L63 57L54 66" stroke-width="4"/>'
       '</g></svg>')
png = subprocess.run(["rsvg-convert", "-w", "100", "-h", "100", "-b", "white"], input=SVG.encode(), check=True, stdout=subprocess.PIPE).stdout
icon = Image.open(io.BytesIO(png)).convert("L")
icon.save(os.path.join(root, "assets/icon.bmp"))
icon.save(os.path.join(root, "docs/icon.png"))
ImageOps.invert(icon).save(os.path.join(root, "assets/icon_f.bmp"))
