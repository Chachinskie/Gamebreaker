"""Read-only roster and EA BIGF inventory. No game data is changed."""
import csv
import json
import struct
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
GAME = ROOT / "game_files"
OUT = ROOT / "ai_output"

def roster():
    p = (GAME / "database" / "xdbplyr.adf").read_bytes()
    t = (GAME / "database" / "xdbteam.adf").read_bytes()
    def table(data, words):
        width, count, strings = struct.unpack_from("<III", data)
        assert width == words
        stride = width * 2
        start = strings - count * stride
        assert 0 <= start <= strings <= len(data)
        return [struct.unpack_from("<" + "H"*width, data, start+i*stride)
                for i in range(count)], strings
    def string(data, base, offset):
        if offset == 65535 or base+offset >= len(data):
            return ""
        return data[base+offset:].split(b"\0",1)[0].decode("latin1")
    teams, ts = table(t,11)
    players, ps = table(p,101)
    result = []
    for i,r in enumerate(players):
        team = teams[r[3]] if r[3] < len(teams) else None
        result.append({"record":i,"player_id":r[0],
            "first":string(p,ps,r[2]),"last":string(p,ps,r[1]),
            "alias":string(p,ps,r[29]),"team_index":r[3],
            "team": " ".join(string(t,ts,team[k]) for k in (0,2)).strip() if team else "",
            "candidate_ref_14":r[14]})
    return result

def archive(path):
    rows = []
    with path.open("rb") as f:
        magic, declared_size, count, end = struct.unpack(">4sIII", f.read(16))
        if magic != b"BIGF" or end != 16+count*9:
            raise ValueError(f"Unexpected anonymous BIGF directory in {path}")
        table = f.read(count*9)
        actual_size = path.stat().st_size
        for i in range(count):
            offset,length,terminator = struct.unpack_from(">IIB",table,i*9)
            if terminator or offset+length > actual_size:
                raise ValueError(f"Invalid entry {i} in {path}")
            f.seek(offset)
            head = f.read(min(length,256))
            row={"index":i,"offset":offset,"length":length,
                 "magic":head[:4].hex(),"header":head[:64].hex()}
            if head[:4] == b"SHPX" and len(head)>=16:
                num=struct.unpack_from("<I",head,8)[0]
                if 16+num*8 <= len(head):
                    row["shpx_items"]=[{"tag":head[16+j*8:20+j*8].decode("latin1"),
                        "offset":struct.unpack_from("<I",head,20+j*8)[0]} for j in range(num)]
            rows.append(row)
    return rows

def main():
    OUT.mkdir(exist_ok=True)
    players=roster()
    with (OUT/"player_roster.csv").open("w",encoding="utf-8-sig",newline="") as f:
        w=csv.DictWriter(f,fieldnames=list(players[0]))
        w.writeheader()
        w.writerows(players)
    data={"players":players,"archives":{}}
    for name in ("xf000001","xf000002"):
        data["archives"][name]=archive(GAME/"xf"/name)
        print(name,len(data["archives"][name]),"entries")
    path=OUT/"player_asset_inventory.json"
    path.write_text(json.dumps(data,separators=(",",":")),encoding="utf-8")
    print("Roster records:",len(players))
    print("Inventory:",path)
    print("Candidate reference field is not yet a verified archive index.")

if __name__=="__main__":
    main()
