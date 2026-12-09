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

# Second pass: visually identified surface art only; exclude sky seams,
# alpha-tested fencing, eyes, teeth, UI, shadow/effect masks and crowd atlases.
EXPANDED = [
    ("2274bf55a95ebffa", "shorts", 4),
    ("92c3252b392df8ba", "jersey", 4),
    ("61a9d12d8f472fdb", "shorts", 4),
    ("929b1bf357a637f7", "shorts", 4),
    ("a0ba42727197049f", "shorts", 4),
    ("b95189a639ae75ec", "shorts", 4),
    ("f2b2b11ffbdc56c6", "shorts", 4),
    ("0e97bb074798af6a", "skin", 4),
    ("3151ec2df91f075e", "hands", 4),
    ("368eaf91e17564fa", "skin", 4),
    ("407acf51b397b567", "skin", 4),
    ("61e94e66265e59bf", "skin", 4),
    ("8d397e613cf3a59e", "skin", 4),
    ("ac145371e5bd4b21", "skin", 4),
    ("b6cd8cb4cd9e23e1", "skin", 4),
    ("be6adbf4c29ba8ba", "hands", 4),
    ("c05f158aaff14ae6", "skin", 4),
    ("cbe24ce058a54cdf", "skin", 4),
    ("d51b456e23c54bea", "skin", 4),
    ("e1698f8b49ac86ac", "skin", 4),
    ("e2419fb719b85e8e", "skin", 4),
    ("ed7097b7739ab1d6", "hands", 4),
    ("ee54375ffb59dd22", "skin", 4),
    ("fb03db892965d31e", "hands", 4),
    ("6476664f6b97b9b1", "skin", 4),
    ("aa270317c2d131db", "skin", 4),
    ("c69fd1ef363eb47b", "skin", 4),
    ("25a215bbb5850360", "shoes", 4),
    ("3a3fdeb63dfaec28", "shoes", 4),
    ("3d85050d7ef4600f", "shoes", 4),
    ("401ebbfa26fd06bb", "shoes", 4),
    ("82b19ee3bfffbb65", "shoes", 4),
    ("cfd612c12a06158a", "shoes", 4),
    ("420de76a25664ffc", "concrete", 2),
    ("67e6c81f71caa5d2", "building", 2),
    ("c45d22a371f20451", "building_atlas", 2),
    ("f6d0897b914b40fa", "building_atlas", 2),
    ("d1c8cc514d0de749", "vegetation", 2),
    ("66458c46a9e88b2b", "grass", 2),
    ("be4787ca97a3c0b7", "building", 2),
    ("c271ff3c6aedb80d", "building", 2),
    ("09d08893c8326883", "window", 4),
    ("7a4b6c36c30c2fa8", "building", 4),
    ("985bd8be8138130c", "building", 4),
    ("a256056f0ff4eb78", "building", 4),
    ("f9feeb6435f5a1ef", "building", 4),
    ("480c59b0dcbbdd23", "building", 4),
    ("5c33a5618e31052f", "metal", 4),
    ("a2a7429c72a08f6d", "building", 4),
    ("c67bd8c5d6b2ee04", "concrete", 4),
    ("d25b6890b17e976c", "asphalt", 4),
    ("d455af98f22e56e3", "metal", 4),
    ("0049a5f4cf11c6de", "metal", 4),
    ("8c370133baf1464b", "metal", 4),
    ("abf613ce8ff9d24f", "metal", 4),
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
    ap.add_argument("--expanded", action="store_true", help="Add curated gameplay surfaces to the pilot")
    args = ap.parse_args()
    selected = PILOT + EXPANDED if args.expanded else PILOT
    dump = args.dump.resolve()
    with (dump / "index.txt").open(encoding="utf-8-sig", errors="replace", newline="") as f:
        entries = {r["fingerprint"].lower(): r for r in csv.DictReader(f, delimiter="\t")
                   if r.get("scene") == "3D"}
    for fp, _, _ in selected:
        if fp not in entries or not (dump / (fp+".png")).is_file():
            raise RuntimeError(f"Missing gameplay texture {fp}; no replacements created.")
    exe, models = get_engine()
    dest = args.mods.resolve() / "HD-Pilot" / "textures"
    dest.mkdir(parents=True, exist_ok=True)
    pairs = []
    with tempfile.TemporaryDirectory(prefix="gb-hd-") as tmp:
        tmp = Path(tmp)
        for i, (fp, kind, scale) in enumerate(selected, 1):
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
                    print(f"[{i}/{len(selected)}] Existing {kind} {fp}", flush=True)
                else:
                    rgb = source.convert("RGB")
                    input_png, ai_png = tmp/"input.png", tmp/"ai.png"
                    rgb.save(input_png)
                    ai_png.unlink(missing_ok=True)
                    print(f"[{i}/{len(selected)}] {kind} {fp}: {w}x{h} -> {expected[0]}x{expected[1]}", flush=True)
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
                    strength = 0.60 if kind in ("face", "jersey", "skin", "hands", "shorts", "shoes", "building_atlas") else 0.85
                    result = Image.blend(baseline, enhanced, strength)
                    result.putalpha(source.getchannel("A").resize(expected, Image.Resampling.BICUBIC))
                    staged = dest / (fp+".tmp.png")
                    result.save(staged, compress_level=4)
                    staged.replace(output)
            pairs.append((fp, kind, original, output))
    for start in range(0, len(pairs), 15):
        name = f"hd-expanded-{1+start//15:02d}.png" if args.expanded else "hd-pilot-comparison.png"
        preview(pairs[start:start+15], Path("texture_review") / name)
    print(f"Created or verified {len(pairs)} HD replacements in {dest}")
    print("Comparison sheets: texture_review")
    print("Original textures are unchanged. Activate using GB_MODS_DIR=remaster_mods.")


if __name__ == "__main__":
    main()
