"""Build local HD texture replacements from the player's own texture dump.

Requires Pillow and the official Real-ESRGAN NCNN Vulkan portable release.
Only code is tracked in Git; original and generated artwork stay local.
"""
import argparse
import csv
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import urllib.request
import zipfile
from PIL import Image, ImageDraw

URL = "https://github.com/xinntao/Real-ESRGAN/releases/download/v0.2.5.0/realesrgan-ncnn-vulkan-20220424-windows.zip"
# Visually classified using gameplay contact sheets. The scale is the final
# scale; the inference itself uses the x4 general-purpose photo model.
PILOT = [
    ("bfe1843ca49c34ef", "court", 2),
    ("141ba7b2e29351e2", "basketball", 4),
    ("00ccb25c949e769c", "face", 4),
    ("5cd037153772243b", "face", 4),
    ("7750ccc43fc7d5f2", "face", 4),
    ("88e17cbfab430f22", "face", 4),
    ("d369e3b311177910", "face", 4),
    ("f73c3ba842cb2c2e", "face", 4),
    ("68f2ba25403dba11", "face", 4),
    ("36c7a9b8a4b45991", "jersey", 4),
    ("44872264556a7f85", "jersey", 4),
    ("a118c86a9aeb521a", "jersey", 4),
    ("c05222532dbf237e", "jersey", 4),
    ("e2c97833edf1e571", "jersey", 4),
    ("fea2a587a86db992", "jersey", 4),
]


def get_engine():
    cache = Path(os.environ.get("LOCALAPPDATA", Path.home())) / "Gamebreaker-tools" / "realesrgan-v0.2.5.0"
    def find():
        for exe in cache.rglob("realesrgan-ncnn-vulkan.exe"):
            models = exe.parent / "models"
            if all((models / ("realesrgan-x4plus." + ext)).is_file() for ext in ("param", "bin")):
                return exe, models
        return None
    result = find()
    if result:
        return result
    cache.mkdir(parents=True, exist_ok=True)
    print("Downloading official portable Real-ESRGAN release...", flush=True)
    with tempfile.TemporaryDirectory() as work:
        archive = Path(work) / "release.zip"
        urllib.request.urlretrieve(URL, archive)
        with zipfile.ZipFile(archive) as z:
            bad = z.testzip()
            if bad:
                raise RuntimeError(f"Corrupt archive member: {bad}")
            z.extractall(cache)
    result = find()
    if not result:
        raise RuntimeError("Official release executable or x4 model not found.")
    return result


def preview(pairs, path):
    sheet = Image.new("RGB", (1200, ((len(pairs)+2)//3)*224), (26, 28, 33))
    draw = ImageDraw.Draw(sheet)
    for i, (fp, kind, before, after) in enumerate(pairs):
        x, y = (i % 3)*400, (i // 3)*224
        draw.text((x+8, y+5), f"{kind} | {fp}", fill="white")
        for j, (title, source) in enumerate((("Original", before), ("AI HD", after))):
            with Image.open(source) as im:
                im = im.convert("RGBA")
                im.thumbnail((188, 178), Image.Resampling.LANCZOS)
                xx = x+5+j*200+(190-im.width)//2
                yy = y+28+(178-im.height)//2
                sheet.paste(im, (xx, yy), im)
            draw.text((x+10+j*200, y+207), title, fill="white")
    path.parent.mkdir(parents=True, exist_ok=True)
    sheet.save(path)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dump", type=Path, default=Path("texture_dump"))
    ap.add_argument("--mods", type=Path, default=Path("remaster_mods"))
    ap.add_argument("--force", action="store_true")
    args = ap.parse_args()
    dump = args.dump.resolve()
    with (dump / "index.txt").open(encoding="utf-8-sig", errors="replace", newline="") as f:
        entries = {r["fingerprint"].lower(): r for r in csv.DictReader(f, delimiter="\t")
                   if r.get("scene") == "3D"}
    for fp, _, _ in PILOT:
        if fp not in entries or not (dump / (fp+".png")).is_file():
            raise RuntimeError(f"Missing gameplay texture {fp}; no replacements created.")
    exe, models = get_engine()
    dest = args.mods.resolve() / "HD-Pilot" / "textures"
    dest.mkdir(parents=True, exist_ok=True)
    pairs = []
    with tempfile.TemporaryDirectory(prefix="gb-hd-") as tmp:
        tmp = Path(tmp)
        for i, (fp, kind, scale) in enumerate(PILOT, 1):
            original = dump / (fp+".png")
            output = dest / (fp+".png")
            with Image.open(original) as source:
                source = source.convert("RGBA")
                w, h = source.size
                expected = (w*scale, h*scale)
                if output.exists() and not args.force:
                    with Image.open(output) as prior:
                        if prior.size != expected:
                            raise RuntimeError(f"Existing replacement has wrong size: {output}")
                    print(f"[{i}/{len(PILOT)}] Existing {kind} {fp}", flush=True)
                else:
                    rgb = source.convert("RGB")
                    input_png, ai_png = tmp/"input.png", tmp/"ai.png"
                    rgb.save(input_png)
                    ai_png.unlink(missing_ok=True)
                    print(f"[{i}/{len(PILOT)}] {kind} {fp}: {w}x{h} -> {expected[0]}x{expected[1]}", flush=True)
                    subprocess.run([str(exe), "-i", str(input_png), "-o", str(ai_png),
                                    "-m", str(models), "-n", "realesrgan-x4plus",
                                    "-s", "4", "-f", "png"], cwd=exe.parent, check=True)
                    with Image.open(ai_png) as enhanced:
                        if enhanced.size != (w*4, h*4):
                            raise RuntimeError(f"Unexpected AI output dimensions for {fp}")
                        enhanced = enhanced.convert("RGB").resize(expected, Image.Resampling.LANCZOS)
                    # Blend with a faithful resize to limit invented facial or
                    # jersey lettering detail. Preserve alpha independently.
                    baseline = rgb.resize(expected, Image.Resampling.LANCZOS)
                    strength = 0.60 if kind in ("face", "jersey") else 0.85
                    result = Image.blend(baseline, enhanced, strength)
                    result.putalpha(source.getchannel("A").resize(expected, Image.Resampling.BICUBIC))
                    staged = dest / (fp+".tmp.png")
                    result.save(staged, compress_level=4)
                    staged.replace(output)
            pairs.append((fp, kind, original, output))
    preview(pairs, Path("texture_review") / "hd-pilot-comparison.png")
    print(f"Created or verified {len(pairs)} HD replacements in {dest}")
    print("Comparison: texture_review/hd-pilot-comparison.png")
    print("Original textures are unchanged. Activate using GB_MODS_DIR=remaster_mods.")


if __name__ == "__main__":
    main()
