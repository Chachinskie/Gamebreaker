"""Offline generative texture pilot. Never modifies active mods or source art."""
import time
from pathlib import Path

import cv2
import numpy as np
import torch
from PIL import Image, ImageDraw
from diffusers import ControlNetModel, StableDiffusionControlNetImg2ImgPipeline

ROOT = Path(__file__).resolve().parents[2]
HD = ROOT / "remaster_mods" / "HD-Pilot" / "textures"
OUT = ROOT / "ai_output" / "texture-pilot"
SAMPLES = [
    ("bfe1843ca49c34ef", "court", "weathered outdoor painted concrete basketball court surface"),
    ("141ba7b2e29351e2", "basketball", "orange brown pebbled basketball leather surface"),
    ("0e97bb074798af6a", "skin", "natural human skin surface texture with fine pores"),
    ("36c7a9b8a4b45991", "jersey", "authentic basketball jersey fabric with fine textile weave"),
]

def preview(rows):
    sheet = Image.new("RGB", (1200, 300 * len(rows)), (25, 27, 32))
    draw = ImageDraw.Draw(sheet)
    for i, (kind, fp, paths) in enumerate(rows):
        y = i * 300
        draw.text((8, y+6), f"{kind} | {fp}", fill="white")
        for j, (label, path) in enumerate(zip(("Current HD", "Raw AI (reference only)", "Protected detail candidate"), paths)):
            x = j * 400
            draw.text((x+8, y+25), label, fill="white")
            with Image.open(path) as im:
                im = im.convert("RGBA")
                im.thumbnail((384, 250), Image.Resampling.LANCZOS)
                sheet.paste(im, (x+(400-im.width)//2, y+43+(250-im.height)//2), im)
    sheet.save(OUT / "comparison.png")

def main():
    for fp, _, _ in SAMPLES:
        if not (HD / (fp+".png")).is_file():
            raise FileNotFoundError(HD / (fp+".png"))
    OUT.mkdir(parents=True, exist_ok=True)
    cn = ControlNetModel.from_pretrained("lllyasviel/control_v11p_sd15_canny",
        dtype=torch.float16, variant="fp16", local_files_only=True, disable_mmap=True)
    pipe = StableDiffusionControlNetImg2ImgPipeline.from_pretrained(
        "SG161222/Realistic_Vision_V5.1_noVAE", controlnet=cn, dtype=torch.float16,
        use_safetensors=True, local_files_only=True, disable_mmap=True)
    pipe.enable_model_cpu_offload()
    rows = []
    for fp, kind, material in SAMPLES:
        src = HD / (fp+".png")
        with Image.open(src) as im:
            base = im.convert("RGBA")
        w,h = base.size
        scale = 512 / max(w,h)
        size = tuple(max(8, int(round(n*scale/8))*8) for n in (w,h))
        inp = base.convert("RGB").resize(size, Image.Resampling.LANCZOS)
        edges = Image.fromarray(cv2.Canny(np.array(inp), 80, 160)).convert("RGB")
        print(f"Generating {kind}: {w}x{h}, inference {size}", flush=True)
        start = time.perf_counter()
        raw = pipe(prompt=f"photographic flat UV texture map of {material}, even diffuse illumination, same colors and exact existing layout, close-up material detail",
            negative_prompt="perspective, new objects, face portrait, new lettering, changed logo, cast shadows, drawing, painting",
            image=inp, control_image=edges, strength=0.4, num_inference_steps=30,
            guidance_scale=6.0, controlnet_conditioning_scale=1.15,
            generator=torch.Generator(device="cuda").manual_seed(42)).images[0]
        raw = raw.convert("RGB").resize((w,h), Image.Resampling.LANCZOS)
        raw_path = OUT / (fp+"-raw.png")
        raw.save(raw_path)
        # Transfer bounded, achromatic fine detail, not newly generated shapes,
        # color, labels, or large-scale illumination. Fade at UV borders.
        rgb = np.array(base.convert("RGB"), dtype=np.float32)
        gray = cv2.cvtColor(np.array(raw, dtype=np.float32), cv2.COLOR_RGB2GRAY)
        detail = gray - cv2.GaussianBlur(gray, (0,0), sigmaX=max(1.0,max(w,h)/180))
        yy,xx = np.ogrid[:h,:w]
        border = np.minimum(np.minimum(xx,w-1-xx),np.minimum(yy,h-1-yy))
        fade = np.clip(border / max(2.0,min(w,h)*0.035),0,1)
        delta = np.clip(detail, -24, 24) * fade * 0.65
        protected = Image.fromarray(np.clip(rgb+delta[:,:,None],0,255).astype(np.uint8))
        protected.putalpha(base.getchannel("A"))
        dest = OUT / (fp+".png")
        protected.save(dest)
        rows.append((kind, fp, (src, raw_path, dest)))
        print(f"{kind}: {time.perf_counter()-start:.2f}s; saved {dest.name}", flush=True)
    preview(rows)
    print(f"REVIEW: {OUT / 'comparison.png'}")
    print("No game files or active texture replacements changed.")

if __name__ == "__main__":
    main()
