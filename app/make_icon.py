import sys, os, subprocess
from PIL import Image, ImageDraw, ImageFilter, ImageChops
src, out_dir = sys.argv[1], sys.argv[2]
im = Image.open(src).convert("RGB")
# crop to logo bounds (non-white pixels)
diff = ImageChops.difference(im, Image.new("RGB", im.size, (255,255,255))).convert("L").point(lambda v: 255 if v > 40 else 0)
logo = im.crop(diff.getbbox())
S = 1024; m = 100; r = 185
canvas = Image.new("RGBA", (S, S), (0,0,0,0))
sh = Image.new("RGBA", (S, S), (0,0,0,0))
ImageDraw.Draw(sh).rounded_rectangle((m, m+14, S-m, S-m+14), r, fill=(0,0,0,90))
canvas.alpha_composite(sh.filter(ImageFilter.GaussianBlur(18)))
ImageDraw.Draw(canvas).rounded_rectangle((m, m, S-m, S-m), r, fill=(255,255,255,255))
w = int((S - 2*m) * 0.74); h = int(logo.height * w / logo.width)
canvas.paste(logo.resize((w, h), Image.LANCZOS), ((S-w)//2, (S-h)//2))
os.makedirs(out_dir, exist_ok=True)
canvas.save(os.path.join(out_dir, "AppIcon_1024.png"))
iconset = os.path.join(out_dir, "AppIcon.iconset"); os.makedirs(iconset, exist_ok=True)
for sz in (16, 32, 128, 256, 512):
    canvas.resize((sz, sz), Image.LANCZOS).save(f"{iconset}/icon_{sz}x{sz}.png")
    canvas.resize((sz*2, sz*2), Image.LANCZOS).save(f"{iconset}/icon_{sz}x{sz}@2x.png")
subprocess.check_call(["iconutil", "-c", "icns", iconset, "-o", os.path.join(out_dir, "AppIcon.icns")])
print("ok", logo.size)
