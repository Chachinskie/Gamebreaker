"""Write exact, portable runtime match keys from a GBMESH01 capture.

Keys exclude pose constants and guest texture addresses. This is a dry-run
identity registry only; it does not activate replacement geometry.
"""
import argparse
import struct
from pathlib import Path

MASK = (1 << 64) - 1

def hash_bytes(data):
    h = 0xcbf29ce484222325
    for b in data:
        h = ((h ^ b) * 0x100000001b3) & MASK
    return h

def read_exact(f, n):
    data = f.read(n)
    if len(data) != n:
        raise ValueError('Truncated capture')
    return data

def keys(path):
    result = []
    with path.open('rb') as f:
        if read_exact(f, 8) != b'GBMESH01':
            raise ValueError('Unsupported capture format')
        frame, = struct.unpack('<I', read_exact(f, 4))
        total = 0
        while header := f.read(16):
            kind, prim, count, _ = struct.unpack('<4I', header)
            if not 3 <= count <= 65536 or not 5 <= prim <= 10 or kind > 5 or len(result) >= 512:
                raise ValueError('Invalid draw header')
            total += count
            if total > 1000000:
                raise ValueError('Capture exceeds index limit')
            texture_scale = read_exact(f, 16)
            texture, _, _ = struct.unpack('<QII', texture_scale)
            read_exact(f, 3072)
            stream = read_exact(f, count * 84)
            sig = hash_bytes(header[:12] + texture_scale + stream)
            result.append((kind, prim, count, texture, sig))
    if not result or len(set(result)) != len(result):
        raise ValueError('Empty or ambiguous capture keys')
    return frame, result

def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('capture', type=Path)
    ap.add_argument('output', type=Path)
    args = ap.parse_args()
    frame, rows = keys(args.capture)
    args.output.write_text('GBKEYS01\n' + ''.join(
        f'{i} {kind} {prim} {count} {texture:016x} {sig:016x}\n'
        for i, (kind, prim, count, texture, sig) in enumerate(rows)), encoding='ascii')
    print(f'[REPLACEMENT] {len(rows)} unique draw keys from frame {frame}; validation only')

if __name__ == '__main__':
    main()
