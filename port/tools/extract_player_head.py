"""Extract a candidate player head and calculate Gamebreaker texture IDs.
Read-only with respect to original game assets and active mods.
"""
import argparse
import json
import struct
from pathlib import Path
from PIL import Image
from io import BytesIO

ROOT = Path(__file__).resolve().parents[2]
MASK = (1 << 64) - 1

def fingerprint(raw, w, h, fmt):
    value = 0x9E3779B97F4A7C15 ^ len(raw)
    for (word,) in struct.iter_unpack("<Q", raw):
        value = ((value ^ word) * 0xFF51AFD7ED558CCD) & MASK
        value ^= value >> 29
    value ^= (fmt << 56) | (w << 28) | h
    value = ((value ^ (value >> 30)) * 0xBF58476D1CE4E5B9) & MASK
    value = ((value ^ (value >> 27)) * 0x94D049BB133111EB) & MASK
    return f"{value ^ (value >> 31):016x}"

def decode(raw, w, h, fourcc):
    header = [124, 0x81007, h, w, len(raw), 0, 1] + [0]*11
    header += [32, 4, int.from_bytes(fourcc, "little"), 0, 0, 0, 0, 0]
    header += [0x1000, 0, 0, 0, 0]
    with Image.open(BytesIO(b"DDS " + struct.pack("<31I", *header) + raw)) as im:
        return im.convert("RGBA")

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("entries", type=int, nargs="+")
    args = ap.parse_args()
    data = json.loads((ROOT/"ai_output/player_asset_inventory.json").read_text(encoding="utf-8"))
    rows = data["archives"]["xf000002"]
    out = ROOT/"ai_output"/"head-extract"
    out.mkdir(parents=True, exist_ok=True)
    with (ROOT/"game_files/xf/xf000002").open("rb") as f:
        for index in args.entries:
            if not 0 <= index < len(rows):
                raise ValueError(f"Invalid entry {index}")
            row = rows[index]
            items = row.get("shpx_items", [])
            for item in items:
                if item["tag"] != "head":
                    continue
                offset = item["offset"]
                f.seek(row["offset"]+offset)
                header = f.read(16)
                w,h = struct.unpack_from("<HH",header,4)
                length = ((w+3)//4)*((h+3)//4)*16
                end = min([row["length"]]+[i["offset"] for i in items if i["offset"]>offset])
                if header[0] != 0x61 or not (0<w<=4096 and 0<h<=4096) or offset+16+length>end:
                    raise ValueError(f"Unsupported head format in entry {index}: {header.hex()}")
                raw = f.read(length)
                if len(raw)!=length:
                    raise ValueError("Truncated texture")
                for fmt,fourcc in [(0x0e,b"DXT3"),(0x0f,b"DXT5")]:
                    fp = fingerprint(raw,w,h,fmt)
                    name = f"entry-{index}-{fourcc.decode()}-{fp}.png"
                    decode(raw,w,h,fourcc).save(out/name)
                    known=(ROOT/"texture_dump"/(fp+".png")).exists()
                    print(f"Entry {index}: {w}x{h} {fourcc.decode()} candidate {fp}; existing dump={known}")
                    print(f"Saved {name}")
    print("Candidate extraction only. Player identity and runtime format not yet validated.")

if __name__ == "__main__":
    main()
