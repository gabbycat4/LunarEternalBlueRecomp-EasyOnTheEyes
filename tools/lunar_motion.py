#!/usr/bin/env python3
"""Read a LUNMOT1 motion log (LunarRecomp --motion-log FILE) and report how Vay moves.

usage: lunar_motion.py LOG [--from F] [--to F] [--csv OUT.csv]

Per second (60 frames) it prints:
  pics   frames whose finished picture differs from the previous frame (= new pictures/s)
  A.h/A.v/B.h/B.v  frames where plane A/B horizontal/vertical scroll changed, with the typical step
  spr    frames where the sprite table changed;  pal  frames where the palette changed
  mode   screen width and h-scroll mode (full/cell/line)
Then totals: scroll step sizes, gaps between scroll changes (1 = every frame, 2 = every other frame ...),
and the longest steady runs, which is what decides how in-between pictures can be made.
"""
import argparse, collections, struct, sys

HS, SAT = 224 * 4, 80 * 8
BASE = 4 + 2 + 2 + 24 + 80 + HS + SAT + 128 + 8 + 8


def s10(v):  # 10-bit signed scroll value
    v &= 0x3FF
    return v - 0x400 if v & 0x200 else v


def records(path):
    with open(path, "rb") as f:
        head = f.read(16)
        if head[:8] != b"LUNMOT1\0":
            sys.exit("not a LUNMOT1 log")
        size, flags = struct.unpack("<II", head[8:16])
        while True:
            r = f.read(size)
            if len(r) < size:
                return
            o = 0
            frame, w, h = struct.unpack_from("<IHH", r, o); o += 8
            reg = r[o:o + 24]; o += 24
            vs = struct.unpack_from("<40H", r, o); o += 80
            hs = r[o:o + HS]; o += HS
            sat = r[o:o + SAT]; o += SAT
            cram = r[o:o + 128]; o += 128
            pic, vram = struct.unpack_from("<QQ", r, o); o += 16
            ram = r[o:o + 0x10000] if flags & 1 else None
            yield {"frame": frame, "w": w, "h": h, "reg": reg, "vs": vs, "hs": hs, "sat": sat,
                   "cram": cram, "pic": pic, "vram": vram, "ram": ram}


def scroll(rec):
    hs = rec["hs"]
    a_h = s10((hs[0] << 8) | hs[1]); b_h = s10((hs[2] << 8) | hs[3])
    return a_h, s10(rec["vs"][0]), b_h, s10(rec["vs"][1])


def sprites(rec):
    """Linked sprite list from sprite 0: tuples (x, y, tile) of up to 80 sprites."""
    sat, out, i, seen = rec["sat"], [], 0, set()
    while i not in seen and len(out) < 80:
        seen.add(i)
        e = sat[i * 8:i * 8 + 8]
        y = ((e[0] << 8) | e[1]) & 0x3FF; link = e[3] & 0x7F
        tile = ((e[4] << 8) | e[5]) & 0x7FF; x = ((e[6] << 8) | e[7]) & 0x1FF
        out.append((x, y, tile))
        if link == 0:
            break
        i = link
    return out


def hmode(reg):
    return {0: "full", 1: "bad", 2: "cell", 3: "line"}[reg[11] & 3]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("log"); ap.add_argument("--from", dest="lo", type=int, default=0)
    ap.add_argument("--to", dest="hi", type=int, default=1 << 60); ap.add_argument("--csv")
    a = ap.parse_args()
    prev = None
    sec = collections.defaultdict(lambda: collections.Counter())
    steps = {k: collections.Counter() for k in ("A.h", "A.v", "B.h", "B.v")}
    gaps = {k: collections.Counter() for k in ("A.h", "A.v", "B.h", "B.v", "pic")}
    last_change = {}
    spr_moves = collections.Counter()
    rows = []
    for r in records(a.log):
        f = r["frame"]
        if f < a.lo or f > a.hi:
            continue
        sc = scroll(r)
        row = {"frame": f, "w": r["w"], "mode": hmode(r["reg"]), "A.h": sc[0], "A.v": sc[1], "B.h": sc[2], "B.v": sc[3],
               "pic_new": 0, "spr_new": 0, "pal_new": 0}
        s = sec[f // 60]
        s["n"] += 1; s[f"w{r['w']}"] += 1; s[f"m_{row['mode']}"] += 1
        if prev:
            psc = scroll(prev)
            for k, v, pv in zip(("A.h", "A.v", "B.h", "B.v"), sc, psc):
                if v != pv:
                    s[k] += 1; d = v - pv
                    steps[k][d] += 1; s[f"{k}:{d}"] += 1
                    if k in last_change:
                        gaps[k][f - last_change[k]] += 1
                    last_change[k] = f
            if r["pic"] != prev["pic"]:
                s["pics"] += 1; row["pic_new"] = 1
                if "pic" in last_change:
                    gaps["pic"][f - last_change["pic"]] += 1
                last_change["pic"] = f
            if r["sat"] != prev["sat"]:
                s["spr"] += 1; row["spr_new"] = 1
                ps, cs = sprites(prev), sprites(r)
                for (x0, y0, _), (x1, y1, _) in zip(ps, cs):
                    if (x0, y0) != (x1, y1):
                        spr_moves[(x1 - x0, y1 - y0)] += 1
            if r["cram"] != prev["cram"]:
                s["pal"] += 1; row["pal_new"] = 1
        rows.append(row); prev = r
    if not rows:
        sys.exit("no records in range")

    def typical(s, k):
        c = {int(x.split(":")[1]): n for x, n in s.items() if x.startswith(k + ":")}
        return ",".join(f"{d:+d}" for d, _ in sorted(c.items(), key=lambda t: -t[1])[:2]) if c else ""

    print(f"frames {rows[0]['frame']}..{rows[-1]['frame']}  ({len(rows)} records)\n")
    print(" sec   pics  A.h(step)     A.v(step)     B.h(step)     B.v(step)     spr  pal  mode")
    for k in sorted(sec):
        s = sec[k]
        w = max((x for x in s if x.startswith("w")), key=lambda x: s[x])[1:]
        m = max((x for x in s if x.startswith("m_")), key=lambda x: s[x])[2:]
        cols = "  ".join(f"{s[c]:3}({typical(s, c):>7})" for c in ("A.h", "A.v", "B.h", "B.v"))
        print(f"{k:4}  {s['pics']:4}  {cols}  {s['spr']:4} {s['pal']:4}  {w}px {m}")
    print("\nscroll step sizes (pixels per change: count)")
    for k, c in steps.items():
        if c:
            print(f"  {k}: " + ", ".join(f"{d:+d}:{n}" for d, n in c.most_common(8)))
    print("\nframes between changes (1 = every frame, 2 = every other frame, ...)")
    for k, c in gaps.items():
        if c:
            print(f"  {k:4}: " + ", ".join(f"{g}:{n}" for g, n in sorted(c.items())[:10]))
    if spr_moves:
        print("\nsprite moves per changed frame (dx,dy: count), top 10")
        print("  " + ", ".join(f"{dx:+d},{dy:+d}:{n}" for (dx, dy), n in spr_moves.most_common(10)))
    if a.csv:
        with open(a.csv, "w") as f:
            keys = list(rows[0])
            f.write(",".join(keys) + "\n")
            for r in rows:
                f.write(",".join(str(r[k]) for k in keys) + "\n")
        print(f"\nper-frame CSV: {a.csv}")


if __name__ == "__main__":
    main()
