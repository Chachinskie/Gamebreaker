"""Export one captured frame of the verified rigid skinning program.

The capture retains original attributes and matrices. OBJ is a static
posed reference, not a rigged character or a replacement-game asset.
No dependencies beyond Python 3.12's standard library.
"""
import argparse
import json
import math
import struct
from pathlib import Path

def unpack(file, fmt):
    size = struct.calcsize(fmt)
    data = file.read(size)
    if len(data) != size:
        raise ValueError("Truncated mesh capture")
    return struct.unpack(fmt, data)

def dot(a,b):
    return sum(x*y for x,y in zip(a,b))

def unit(n):
    length = math.sqrt(dot(n,n))
    if not math.isfinite(length) or length < 1e-9:
        return (0.,0.,1.)
    return tuple(x/length for x in n)

def triangles(ids, prim):
    if prim == 5:
        groups = (ids[i:i+3] for i in range(0,len(ids)-2,3))
    elif prim == 6:
        groups = ((ids[i],ids[i+1],ids[i+2]) if i%2==0 else
                  (ids[i+1],ids[i],ids[i+2]) for i in range(len(ids)-2))
    elif prim in (7,10):
        groups = ((ids[0],ids[i],ids[i+1]) for i in range(1,len(ids)-1))
    elif prim == 8:
        groups = (t for i in range(0,len(ids)-3,4) for t in
                  ((ids[i],ids[i+1],ids[i+2]),(ids[i],ids[i+2],ids[i+3])))
    elif prim == 9:
        groups = (t for i in range(0,len(ids)-3,2) for t in
                  ((ids[i],ids[i+1],ids[i+3]),(ids[i],ids[i+3],ids[i+2])))
    else:
        raise ValueError(f"Unsupported primitive {prim}")
    return [tuple(t) for t in groups if len(set(t))==3]

def decode(path):
    with path.open("rb") as f:
        if f.read(8)!=b"GBMESH01":
            raise ValueError("Unknown capture format")
        frame,=unpack(f,"<I")
        sections=[]
        while True:
            head=f.read(16)
            if not head:
                break
            if len(head)!=16:
                raise ValueError("Truncated draw header")
            kind,prim,count,offset=struct.unpack("<4I",head)
            if not 3<=count<=65536 or len(sections)>=512:
                raise ValueError("Invalid draw size")
            texhash,su,sv=unpack(f,"<Q2f")
            constants=unpack(f,"<768f")
            matrices=[constants[i:i+4] for i in range(0,768,4)]
            verts=[]; ids=[]; cache={}; bones=set()
            for _ in range(count):
                idx,*a=unpack(f,"<I20f")
                if idx in cache:
                    ids.append(cache[idx])
                    continue
                if not all(math.isfinite(x) for x in a):
                    raise ValueError("Nonfinite source vertex")
                pos=a[0:4]; uv=a[4:6]; normal=a[16:19]
                bone=96+math.floor(a[12]+.001)
                if not 0<=bone<=189:
                    raise ValueError(f"Invalid bone constant index {bone}")
                bones.add(bone)
                rows=matrices[bone:bone+3]
                posed=tuple(dot(pos,r) for r in rows)
                n=unit(tuple(dot(normal,r[:3]) for r in rows))
                if not all(math.isfinite(x) for x in posed):
                    raise ValueError("Nonfinite posed position")
                cache[idx]=len(verts); ids.append(len(verts))
                verts.append((posed,(uv[0]*su,1-uv[1]*sv),n))
            faces=triangles(ids,prim)
            sections.append((dict(kind=kind,primitive=prim,texture_hash=f"{texhash:016x}",
                                 guest_texture_offset=f"{offset:08x}",bone_constant_indices=sorted(bones),
                                 vertices=len(verts),triangles=len(faces)),verts,faces))
        if not sections:
            raise ValueError("No captured mesh sections")
        return frame,sections

def subdivide(verts,faces):
    out=list(verts); edges={}
    def mid(i,j):
        key=tuple(sorted((i,j)))
        if key in edges:
            return edges[key]
        p,u,n=out[i]; q,v,m=out[j]
        center=tuple((a+b)*.5 for a,b in zip(p,q))
        edge=tuple(b-a for a,b in zip(p,q))
        dn=dot(edge,n)*.5; dm=-dot(edge,m)*.5
        delta=tuple(-.5*(dn*a+dm*b) for a,b in zip(n,m))
        cap=.035*math.sqrt(dot(edge,edge))
        scale=min(1.,cap/max(math.sqrt(dot(delta,delta)),1e-9))
        point=tuple(a+scale*b for a,b in zip(center,delta))
        index=len(out)
        out.append((point,tuple((a+b)*.5 for a,b in zip(u,v)),unit(tuple(a+b for a,b in zip(n,m)))))
        edges[key]=index
        return index
    refined=[]
    for a,b,c in faces:
        ab,bc,ca=mid(a,b),mid(b,c),mid(c,a)
        refined.extend(((a,ab,ca),(ab,b,bc),(ca,bc,c),(ab,bc,ca)))
    return out,refined

def write_obj(path,sections,refine=False):
    offset=1
    with path.open("w",encoding="ascii") as f:
        f.write("# Static posed draw references; sections may have different model spaces.\n")
        for i,(meta,verts,faces) in enumerate(sections):
            if refine:
                verts,faces=subdivide(verts,faces)
            f.write(f"o draw_{i:03d}_class_{meta['kind']}_{meta['texture_hash']}\n")
            for p,uv,n in verts:
                f.write("v %.8g %.8g %.8g\n"%p)
            for p,uv,n in verts:
                f.write("vt %.8g %.8g\n"%uv)
            for p,uv,n in verts:
                f.write("vn %.8g %.8g %.8g\n"%n)
            for face in faces:
                f.write("f "+" ".join(f"{j+offset}/{j+offset}/{j+offset}" for j in face)+"\n")
            offset+=len(verts)

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("capture",type=Path)
    args=parser.parse_args()
    frame,sections=decode(args.capture)
    base=args.capture.with_suffix("")
    write_obj(base.with_name(base.name+"_original.obj"),sections)
    write_obj(base.with_name(base.name+"_subdivided.obj"),sections,True)
    meta=[s[0] for s in sections]
    count=sum(m["triangles"] for m in meta)
    result=dict(frame=frame,sections=len(sections),original_triangles=count,
                subdivided_triangles=count*4,original_vertices=sum(m["vertices"] for m in meta),
                warning="Static posed draw references, not a complete rig or character identity mapping",
                draws=meta)
    base.with_name(base.name+"_summary.json").write_text(json.dumps(result,indent=2),encoding="utf-8")
    print(f"[MESH] exported frame={frame} sections={len(sections)} triangles={count} -> {count*4}")
    print(f"[MESH] files: {base.name}_original.obj, {base.name}_subdivided.obj, {base.name}_summary.json")

if __name__=="__main__":
    main()
