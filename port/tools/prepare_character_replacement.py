"""Validate an edited palette-reference GLB and prepare an offline mesh package.

This deliberately does not install a runtime hook. Source geometry identities
are exact capture signatures; their stability across matches still needs proof.
Supports the reference exporter's layout, not arbitrary glTF skeletons.
"""
import argparse
import hashlib
import json
import math
import struct
from pathlib import Path

def require(ok, message):
    if not ok:
        raise ValueError(message)

def take(f, n):
    data = f.read(n)
    require(len(data) == n, "Truncated source capture")
    return data

def source_sections(path):
    sections = []
    with path.open("rb") as f:
        require(take(f, 8) == b"GBMESH01", "Unknown source capture")
        frame, = struct.unpack("<I", take(f, 4))
        while header := f.read(16):
            kind, prim, count, offset = struct.unpack("<4I", header)
            require(prim == 6 and 3 <= count <= 65536 and len(sections) < 512,
                    "Unsupported source draw")
            texture, su, sv = struct.unpack("<Q2f", take(f, 16))
            constants = take(f, 3072)
            stream = take(f, count * 84)
            palette = set()
            for i in range(count):
                bone = struct.unpack_from("<f", stream, i * 84 + 52)[0]
                slot = 96 + math.floor(bone + .001)
                require(0 <= slot <= 188, "Invalid source palette index")
                palette.add(slot)
            signature = hashlib.sha256(header[:12] + struct.pack("<Q2f", texture, su, sv) + stream).hexdigest()
            sections.append(dict(texture_hash=f"{texture:016x}", kind=kind,
                source_signature=signature, palette_constant_indices=sorted(palette),
                guest_offset=f"{offset:08x}", source_draw=len(sections)))
    require(sections, "Empty source capture")
    return frame, sections

def load_glb(path):
    data = path.read_bytes()
    require(20 <= len(data) <= 256 * 1024 * 1024, "GLB size outside limits")
    magic, version, length = struct.unpack_from("<4sII", data)
    require(magic == b"glTF" and version == 2 and length == len(data), "Invalid GLB")
    n, typ = struct.unpack_from("<I4s", data, 12)
    require(typ == b"JSON" and 20+n+8 <= len(data), "Invalid GLB JSON")
    doc = json.loads(data[20:20+n])
    m, typ = struct.unpack_from("<I4s", data, 20+n)
    require(typ == b"BIN\0" and 28+n+m == len(data), "Expected one embedded BIN chunk")
    require(len(doc.get("buffers", [])) == 1 and "uri" not in doc["buffers"][0],
            "External buffers not supported")
    return doc, memoryview(data)[28+n:]

def accessor(doc, binary, idx, typ, accepted, limit):
    a = doc["accessors"][idx]
    require(a["type"] == typ and a["componentType"] in accepted and
            not a.get("normalized") and "sparse" not in a, "Unsupported accessor")
    v = doc["bufferViews"][a["bufferView"]]
    require(v["buffer"] == 0, "Unexpected buffer")
    width = {"SCALAR":1,"VEC2":2,"VEC3":3,"VEC4":4}[typ]
    fmt = "<" + {5126:"f",5121:"B",5123:"H",5125:"I"}[a["componentType"]]*width
    size = struct.calcsize(fmt); count = a["count"]
    start = v.get("byteOffset",0)+a.get("byteOffset",0)
    stride = v.get("byteStride", size)
    end = start+(count-1)*stride+size
    require(0 < count <= limit and stride >= size and
            0 <= v.get("byteOffset",0) <= start <= end <= len(binary) and
            end <= v.get("byteOffset",0)+v["byteLength"], "Invalid accessor range")
    return [struct.unpack_from(fmt,binary,start+i*stride) for i in range(count)]

def prepare(capture, glb, output):
    frame, source = source_sections(capture)
    doc, binary = load_glb(glb)
    meshes = doc["meshes"]
    require(len(meshes)==len(source), "Source section count changed")
    manifest = []
    payload = bytearray()
    for i, (mesh, src) in enumerate(zip(meshes, source)):
        extras = mesh.get("extras", {})
        for key in ("texture_hash","kind","palette_constant_indices","guest_offset"):
            require(extras.get(key)==src[key], f"Section {i}: {key} mismatch")
        require(len(mesh["primitives"])==1, f"Section {i}: expected one primitive")
        p = mesh["primitives"][0]
        require(p.get("mode",4)==4, "Expected triangle list")
        require("targets" not in p, "Morph targets not yet supported")
        a=p["attributes"]
        pos=accessor(doc,binary,a["POSITION"],"VEC3",{5126},500000)
        norm=accessor(doc,binary,a["NORMAL"],"VEC3",{5126},500000)
        uv=accessor(doc,binary,a["TEXCOORD_0"],"VEC2",{5126},500000)
        joints=accessor(doc,binary,a["JOINTS_0"],"VEC4",{5121,5123},500000)
        weights=accessor(doc,binary,a["WEIGHTS_0"],"VEC4",{5126},500000)
        indices=accessor(doc,binary,p["indices"],"SCALAR",{5121,5123,5125},1500000)
        require(len(pos)==len(norm)==len(uv)==len(joints)==len(weights),
                "Attribute count mismatch")
        require(len(indices)%3==0 and max(x[0] for x in indices)<len(pos),
                "Invalid triangle indices")
        require(all(len(set(x[0] for x in indices[k:k+3]))==3
                    for k in range(0,len(indices),3)), "Degenerate triangle index")
        nodes=[n for n in doc.get("nodes",[]) if n.get("mesh")==i]
        require(len(nodes)==1 and "skin" in nodes[0], "Missing section skin")
        require(not any(k in nodes[0] for k in ("matrix","translation","rotation","scale")),
                "Mesh node transforms must be applied before export")
        skin=doc["skins"][nodes[0]["skin"]]
        palette=src["palette_constant_indices"]
        require(len(skin["joints"])==len(palette), "Joint count mismatch")
        for node,slot in zip(skin["joints"],palette):
            require(doc["nodes"][node].get("extras",{}).get("constant_index")==slot,
                    "Palette joint order mismatch")
        offset=len(payload)
        for xyz,n,st,j,w in zip(pos,norm,uv,joints,weights):
            require(all(math.isfinite(x) for x in (*xyz,*n,*st,*w)), "Nonfinite vertex")
            require(all(0<=x<=1 for x in w) and abs(sum(w)-1)<1e-4,
                    "Invalid weights")
            require(all(x<len(palette) for x in j), "Joint outside palette")
            magnitude=math.sqrt(sum(x*x for x in n))
            require(magnitude>1e-8,"Zero normal")
            n=tuple(x/magnitude for x in n)
            # Store actual legacy constant indices, not glTF-local joint indices.
            slots=[palette[x] for x in j]
            payload.extend(struct.pack("<8f4H4f",*xyz,*n,*st,*slots,*w))
        index_offset=len(payload)
        for (idx,) in indices:
            payload.extend(struct.pack("<I",idx))
        manifest.append(dict(src,vertices=len(pos),triangles=len(indices)//3,
                             vertex_offset=offset,index_offset=index_offset,vertex_stride=56))
    require(len({m["source_signature"] for m in manifest})==len(manifest),
            "Ambiguous exact geometry signatures")
    metadata=dict(format="GBREPL01",source_frame=frame,
                  coordinate_space="legacy neutral mesh space",
                  status="offline only; no runtime importer installed",
                  sections=manifest)
    header=json.dumps(metadata,separators=(",",":"),allow_nan=False).encode()
    output.write_bytes(b"GBREPL01"+struct.pack("<I",len(header))+header+payload)
    print(f"[REPLACEMENT] {len(manifest)} sections, "
          f"{sum(m['vertices'] for m in manifest):,} vertices, "
          f"{sum(m['triangles'] for m in manifest):,} triangles")
    print(f"[REPLACEMENT] {output} ({output.stat().st_size:,} bytes), offline validation only")

if __name__=="__main__":
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("capture",type=Path)
    ap.add_argument("model",type=Path)
    ap.add_argument("output",type=Path)
    a=ap.parse_args()
    prepare(a.capture,a.model,a.output)
