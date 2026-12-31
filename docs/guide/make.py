#!/usr/bin/env python3
"""Builds the user guide: the pictures, then the PDF that ships with Crucible.

  python3 docs/guide/make.py [folder of pictures from DawTests --guide-shoot]

With a folder: crops the pictures into docs/guide/img. Always: prints index.html to docs/CDMC Crucible User Guide.pdf
(needs Pillow and Playwright's Chromium). The version on the cover comes from CMakeLists.txt."""
import re, sys
from pathlib import Path
here = Path(__file__).resolve().parent
root = here.parent.parent

def pictures(src):
    from PIL import Image, ImageDraw, ImageFont, ImageFilter
    img = here / "img"
    def load(n): return Image.open(src / f"{n}.png").convert("RGB")
    def save(im, name, width, q=88):
        if im.width > width: im = im.resize((width, round(im.height * width / im.width)), Image.LANCZOS)
        im.save(img / f"{name}.jpg", quality=q, subsampling=0, optimize=True)
    over = load("overview")                                  # 1600 x 1000 at 2x
    W, H = over.size
    # the numbers of "The window"
    spots = [(40, 24), (352, 18), (1108, 18), (1436, 18), (352, 66), (14, 180), (1080, 134), (1246, 160), (14, 858), (560, 980)]
    numbered = over.convert("RGBA")
    glow = Image.new("RGBA", numbered.size); d = ImageDraw.Draw(glow)
    for x, y in spots: d.ellipse([2*x-34, 2*y-34, 2*x+34, 2*y+34], fill=(255, 60, 66, 170))
    numbered = Image.alpha_composite(numbered, glow.filter(ImageFilter.GaussianBlur(10)))
    d = ImageDraw.Draw(numbered)
    try: font = ImageFont.truetype("/usr/share/fonts/opentype/inter/Inter-ExtraBold.otf", 30)
    except OSError: font = ImageFont.load_default(30)
    for i, (x, y) in enumerate(spots, 1):
        d.ellipse([2*x-26, 2*y-26, 2*x+26, 2*y+26], fill=(227, 38, 43), outline=(255, 255, 255), width=3)
        d.text((2*x, 2*y), str(i), fill="white", font=font, anchor="mm")
    save(numbered.convert("RGB"), "overview", 2200)
    save(load("cover"), "cover_app", 2400, 90)
    save(over.crop((0, 0, W, 244)), "header", 2200)
    save(over.crop((680, 146, W, 244)), "stagebar", 2000)
    m = load("markers"); save(m.crop((0, 240, 2480, 900)), "markers", 2000)
    save(load("mastering"), "mastering", 2200)
    save(load("empty"), "empty", 1800)
    save(load("projects"), "projects", 1800)
    save(load("soundlane"), "soundlane", 2200)
    save(load("beforemix"), "beforemix", 900)
    w = load("working")
    save(w.crop((1130, 540, 2070, 1460)), "working", 940)
    for n in ("chain_vocal", "chain_guitar"):
        c = load(n); save(c.crop((0, 0, c.width, 1156)), n, 760)
    s = load("suggestions"); save(s.crop((0, 0, s.width, 1090)), "suggestions", 760)
    r = load("review"); save(r.crop((0, 0, r.width, 730)), "review", 760)

def pdf():
    from playwright.sync_api import sync_playwright
    version = re.search(r"project\(CD_DAW VERSION ([\d.]+)", (root / "CMakeLists.txt").read_text()).group(1)
    page_html = here / "index.html"
    s = page_html.read_text()
    s2 = re.sub(r'(<span id="version">)[^<]*(</span>)', rf"\g<1>VERSION {version}\g<2>", s)
    if s2 != s: page_html.write_text(s2)
    with sync_playwright() as p:
        b = p.chromium.launch()
        pg = b.new_page()
        pg.goto(page_html.as_uri(), wait_until="networkidle")
        pg.pdf(path=str(root / "docs" / "CDMC Crucible User Guide.pdf"), prefer_css_page_size=True, print_background=True)
        b.close()

if __name__ == "__main__":
    if len(sys.argv) > 1: pictures(Path(sys.argv[1]))
    pdf()
