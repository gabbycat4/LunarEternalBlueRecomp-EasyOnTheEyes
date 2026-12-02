#!/usr/bin/env python3
"""Lunar: Eternal Blue (Sega CD) native-catalog pipeline, phase by phase.

  capture  run every capture profile in tools/lunar_recipe.json through the diagnostic probe
           (original code, interpreted) with executed-PC export -> work/gen/captures/<id>/
  analyze  union the executed Main/Sub PCs and report which memory regions run code,
           and which of them the recipe's images already cover

  generate build the code generators, derive every native image (static files + capture-derived
           RAM variants), generate + audit each catalog, generate the Z80 catalog
           -> work/gen/catalogs/ (images.json, cmake cache for the build phase)

Run from anywhere:  python3 tools/lunar_generate.py capture [--only ID] [--force]
                    python3 tools/lunar_generate.py analyze
                    python3 tools/lunar_generate.py generate [--jobs N] [--plan-only]
                    python3 tools/lunar_generate.py build [--jobs N]
  build    configure + compile the native game (build/native/LunarRecomp) from work/gen/catalogs
The probe is the one tools/lunar_probe.sh builds (build/tools), with
patches/segacdrecomp-probe.patch applied to the engine (step limit + Main vector states).
"""
from __future__ import annotations
import argparse, hashlib, json, os, re, shutil, subprocess, sys, time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
RECIPE = ROOT / "tools" / "lunar_recipe.json"
BIOS = ROOT / "Sega CD (U) - Model 1 v1.10 (1992).bin"
TRACK01 = ROOT / "Lunar Eternal Blue.bin"   # single-file rip: track 1 = its first TRACK01_SECTORS sectors
TRACK01_SECTORS = 199_641                    # notes.txt Phase 0 (cue INDEX 01 of track 2 = 44:21:66)
DISC = ROOT / "work" / "lunar.sgcd"
GEN = ROOT / "work" / "gen"
FRAME_CLOCKS = 12_500_000 * 262 * 3420 / 53_693_175   # sub clocks per video frame


def sha_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def sha_track01() -> str:
    """SHA-256 of the raw data track only (the .bin also holds the two audio tracks)."""
    h = hashlib.sha256(); left = TRACK01_SECTORS * 2352
    with TRACK01.open("rb") as f:
        while left:
            chunk = f.read(min(left, 1 << 20))
            if not chunk:
                die(f"{TRACK01} is shorter than its data track")
            h.update(chunk); left -= len(chunk)
    return h.hexdigest()


def die(msg: str) -> None:
    print("lunar_generate:", msg, file=sys.stderr)
    raise SystemExit(1)


def load_recipe() -> dict:
    r = json.loads(RECIPE.read_text())
    if not r.get("schema", "").startswith("LunarOwnedNativeRecipe"):
        die("unexpected recipe schema")
    return r


def check_inputs(r: dict) -> None:
    if sha_file(BIOS) != r["inputs"]["bios_sha256"]:
        die(f"BIOS is not the qualified US Model 1 v1.10: {BIOS}")
    if sha_track01() != r["inputs"]["disc_track01_sha256"]:
        die(f"Lunar data track does not match the qualified dump: {TRACK01}")
    if not DISC.is_file():
        die("work/lunar.sgcd missing (convert with the engine's tools/segacd/disc_image.py)")


def find_probe() -> Path:
    hits = [p for p in (ROOT / "build" / "tools").rglob("segacd_bios_floor_probe") if p.is_file() and os.access(p, os.X_OK)]
    if not hits:
        die("probe not built; run tools/lunar_probe.sh once first")
    return hits[0]


def frames(spec) -> str:
    if isinstance(spec, list):
        return ",".join(map(str, spec))
    if isinstance(spec, str) and spec.startswith("range:"):
        a, b, step = map(int, spec.split(":")[1:])
        out = list(range(a, b + 1, step))
        if len(out) > 64:
            die(f"snapshot range {spec} has {len(out)} frames (probe max 64)")
        return ",".join(map(str, out))
    return str(spec)


def backup_bytes(seed: dict, captures: Path) -> bytes:
    kind = seed.get("kind")
    if kind == "blank":   # BIOS-formatted empty backup RAM (release-safe; tools/segacd_blank_bram.py)
        sys.path.insert(0, str(ROOT / "tools"))
        import segacd_blank_bram
        return segacd_blank_bram.blank()
    if kind == "fill":
        return bytes([int(seed.get("value", 255))]) * 8192
    if kind == "file":
        data = (ROOT / seed["path"]).read_bytes()
    elif kind == "profile":
        data = (captures / seed["profile"] / "backup-ram.bin").read_bytes()
    else:
        die(f"unknown backup kind {kind}")
    if hashlib.sha256(data).hexdigest() != seed["sha256"] or len(data) != 8192:
        die(f"backup seed hash/size mismatch: {seed}")
    return data


def capture(args) -> None:
    r = load_recipe(); check_inputs(r)
    if (ROOT / "build" / "tools" / "CMakeCache.txt").exists():   # pick up probe patches
        quiet_build(["cmake", "--build", str(ROOT / "build" / "tools"), "--target", "segacd_bios_floor_probe"])
    probe = find_probe()
    captures = GEN / "captures"; captures.mkdir(parents=True, exist_ok=True)
    probe_sha = sha_file(probe)
    for prof in r["capture_profiles"]:
        pid = prof["id"]
        if args.only and pid not in args.only:
            continue
        out = captures / pid
        spec_sha = hashlib.sha256(json.dumps(prof, sort_keys=True).encode()).hexdigest()
        prov = out / "capture-provenance.json"
        if out.exists():
            old = json.loads(prov.read_text()) if prov.exists() else {}
            if old.get("profile_spec_sha256") == spec_sha and old.get("probe_sha256") == probe_sha and not args.force:
                print(f"[{pid}] up to date, skipped"); continue
            if not args.force:
                die(f"[{pid}] exists but its spec/probe changed; rerun with --force")
            shutil.rmtree(out)   # regenerated from the same recipe; the old run is not kept (disk space)
        out.mkdir(parents=True)
        bram = out / "input-backup.bin"; bram.write_bytes(backup_bytes(prof.get("backup", {"kind": "fill"}), captures))
        env = {k: v for k, v in os.environ.items() if not k.startswith("SEGACD_PROBE_")}
        env.update({"SDL_AUDIODRIVER": "dummy", "SEGACD_PROBE_BRAM_IMAGE": str(bram),
                    "SEGACD_PROBE_PC_ROOTS": "1", "SEGACD_PROBE_VECTOR_CHANGES": "1",
                    "SEGACD_PROBE_MAIN_VECTOR_CHANGES": "1",
                    "SEGACD_PROBE_MAX_STEPS": "20000000000",
                    "SEGACD_PROBE_SNAPSHOT_FRAMES": frames(prof["snapshot_frames"])})
        if prof.get("pads"):
            env["SEGACD_PROBE_PAD_EVENTS"] = prof["pads"]; env["SEGACD_PROBE_PAD_EVENTS_OVERRIDE_START"] = "1"
        cmd = [str(probe), str(BIOS), str(int(prof["subclock_deadline"])), str(out), str(DISC)]
        t = time.time()
        print(f"[{pid}] running to frame ~{int(prof['subclock_deadline'] / FRAME_CLOCKS)} ...", flush=True)
        with (out / "probe.log").open("wb") as log:
            rc = subprocess.run(cmd, env=env, stdout=log, stderr=subprocess.STDOUT).returncode
        if rc:
            die(f"[{pid}] probe exit {rc}; see {out / 'probe.log'}")
        arts = [{"path": p.relative_to(out).as_posix(), "sha256": sha_file(p)} for p in sorted(out.rglob("*")) if p.is_file()]
        prov.write_text(json.dumps({"profile_spec_sha256": spec_sha, "probe_sha256": probe_sha,
                                    "bios_sha256": r["inputs"]["bios_sha256"], "disc_sgcd_sha256": sha_file(DISC),
                                    "command": cmd, "seconds": round(time.time() - t, 1),
                                    "artifacts": arts}, indent=1) + "\n")
        print(f"[{pid}] done in {time.time() - t:.0f} s, {len(arts)} files")


MAIN_REGIONS = [(0x000000, 0x020000, "BIOS ROM"), (0x020000, 0x040000, "PRG-RAM window"),
                (0x200000, 0x240000, "Word RAM"), (0xFF0000, 0xFF0200, "RAM boot/IP"),
                (0xFF0200, 0xFFEC00, "RAM MAINPRG"), (0xFFEC00, 0xFFFD00, "RAM high"),
                (0xFFFD00, 0x1000000, "RAM BIOS vectors")]
SUB_REGIONS = [(0x000000, 0x006000, "Sub BIOS"), (0x006000, 0x00D800, "SP"),
               (0x00D800, 0x010000, "PRG low buffers"), (0x010000, 0x030000, "ASTART (game)"),
               (0x030000, 0x080000, "PRG RAM high (L2DEMO $30000)"),
               (0x080000, 0x0E0000, "Word RAM (sub)"), (0x0E0000, 0x1000000, "other")]


def read_roots(captures: Path, cpu: str) -> dict[int, set[str]]:
    seen: dict[int, set[str]] = {}
    for prof in sorted(p for p in captures.iterdir() if p.is_dir() and ".old" not in p.name):
        for f in sorted(prof.glob(f"floor-pc-roots-epoch-*-{cpu}.txt")):
            for line in f.read_text().split():
                try:
                    pc = int(line, 16)
                except ValueError:
                    continue
                seen.setdefault(pc, set()).add(prof.name)
    return seen


def analyze(args) -> None:
    r = load_recipe()
    captures = GEN / "captures"
    if not captures.is_dir():
        die("no captures yet; run the capture phase")
    report = {}
    for cpu, regions in (("main", MAIN_REGIONS), ("sub", SUB_REGIONS)):
        pcs = read_roots(captures, cpu)
        print(f"\n== {cpu.upper()}: {len(pcs)} distinct executed PCs")
        rows = []
        for lo, hi, name in regions:
            inside = sorted(pc for pc in pcs if lo <= pc < hi)
            if not inside:
                continue
            spans, start, prev = [], inside[0], inside[0]
            for pc in inside[1:]:
                if pc - prev > 0x400:
                    spans.append((start, prev)); start = pc
                prev = pc
            spans.append((start, prev))
            profs = sorted(set().union(*(pcs[pc] for pc in inside)))
            print(f"  {name:20} {len(inside):6} PCs  {lo:06X}-{hi - 1:06X}  in: {', '.join(profs)}")
            for a, b in spans:
                print(f"      span {a:06X}..{b:06X} ({b - a + 2} bytes)")
            rows.append({"region": name, "count": len(inside), "spans": [[a, b] for a, b in spans], "profiles": profs})
        report[cpu] = rows
        images = [i for i in r.get("images", []) if i["cpu"].lower() == cpu]
        if images:
            uncovered = [pc for pc in pcs if not any(i["load_base"] <= pc < i["load_base"] + i["bytes"] for i in images)]
            print(f"  not covered by recipe images: {len(uncovered)}")
    (GEN / "analysis.json").write_text(json.dumps(report, indent=1) + "\n")
    print(f"\nwritten {GEN / 'analysis.json'}")


# ----------------------------------------------------------------------------------- generate
ENGINE = ROOT / "external" / "segacdrecomp"
GENESIS = ENGINE / "external" / "segagenesisrecomp"
Z80_FRONTEND = ROOT / "external" / "z80-frontend"
MODE_1M, RET = 4, 1
EVERY_WORD = "every-word"

MAIN_DYNAMIC = [(0xFF0000, 0xFF0200, "ram_boot"), (0xFF0200, 0xFFEC00, "ram_mainprg"),
                (0xFFEC00, 0xFFFD00, "ram_high"), (0xFFFD00, 0x1000000, "ram_vectors"),
                (0x200000, 0x240000, "word")]
# Lunar Sub PRG RAM (measured boot3): SP $6000-$D7FF, ASTART $10000-$2F051 (resident game
# program), L2DEMO $30000 (cutscene player). Names only label the generated images.
SUB_DYNAMIC = [(0x000000, 0x006000, "prg_bios"), (0x006000, 0x00D800, "prg_sp"),
               (0x00D800, 0x010000, "prg_low"), (0x010000, 0x030000, "prg_game"),
               (0x030000, 0x080000, "prg_high")]


def sysarea() -> bytes:
    with TRACK01.open("rb") as f:
        out = b""
        for n in range(16):
            f.seek(n * 2352 + 16); out += f.read(2048)
    return out


def iso_file(name: str) -> bytes:
    import struct
    with TRACK01.open("rb") as f:
        def rd(lba, size):
            out = b""
            for i in range((size + 2047) // 2048):
                f.seek((lba + i) * 2352 + 16); out += f.read(2048)
            return out[:size]
        pvd = rd(16, 2048); root = pvd[156:190]
        data = rd(struct.unpack("<I", root[2:6])[0], struct.unpack("<I", root[10:14])[0]); i = 0
        while i < len(data):
            l = data[i]
            if l == 0:
                i = (i // 2048 + 1) * 2048; continue
            rec = data[i:i + l]; n = rec[33:33 + rec[32]].decode(errors="replace").split(";")[0]
            if n == name:
                return rd(struct.unpack("<I", rec[2:6])[0], struct.unpack("<I", rec[10:14])[0])
            i += l
    die(f"{name} not on disc")


def static_images(bios: bytes) -> list[dict]:
    """Lunar's code files at the addresses measured in the boot3 probe snapshots (notes.txt)."""
    import struct
    sa = sysarea()
    sp_off, sp_size = struct.unpack(">II", sa[0x40:0x48])   # boot header: SP $800 / $7800
    rows = [("MAIN", "segacd_bios", 0x000000, bios, "qualified BIOS ROM"),
            ("MAIN", "segacd_boot_main", 0xFF0000, sa[0x200:0x8000], "disc system area $200-$7FFF (BIOS loads IP to $FF0000)"),
            ("SUB", "segacd_boot_sub", 0x006000, sa[sp_off:sp_off + sp_size], f"SP (disc ${sp_off:X}, ${sp_size:X} bytes; BIOS loads to $6000)"),
            ("SUB", "lunar_astart", 0x010000, iso_file("ASTART.BIN"), "ASTART.BIN, resident Sub game program (SP jmp $10000)"),
            ("SUB", "lunar_l2demo", 0x030000, iso_file("L2DEMO.BIN"), "L2DEMO.BIN, Sub cutscene/anime player"),
            ("MAIN", "lunar_bstart_word", 0x200000, iso_file("BSTART.BIN"), "BSTART.BIN in Word RAM 2M (its copy loop runs there)"),
            ("MAIN", "lunar_bstart", 0xFF0000, iso_file("BSTART.BIN"), "BSTART.BIN copied to Main RAM $FF0000 (resident Main program)"),
            ("MAIN", "lunar_mainmus", 0xFF4200, iso_file("MAINMUS.BIN"), "MAINMUS.BIN, Main-side sound/Z80 loader"),
            ("SUB", "lunar_pcmdrv", 0x00EE00, iso_file("PCMDRV.BIN"), "PCMDRV.BIN, Sub PCM driver (measured at $EE00)"),
            ("MAIN", "lunar_idata_ff6500", 0xFF6500, iso_file("IDATA.BIN")[0xA56A:0xAD12], "IDATA.BIN entry $A56A-$AD12 (container table entry 4), copied to $FF6500"),
            # measured Dec 1 (native stop sub=$89A12 at the cave after the opening movie, --dump
            # word-ram.bin): IDATA entries 14-15 ($1A0B0-$1F68C) sit in Word RAM 2M at Sub
            # $8502C-$8A607 (IDATA offset - $15084); entry 15 = Sub field program (absolute refs
            # like lea $828E8,a6 -> fixed load address).
            ("SUB", "lunar_idata_e14_15", 0x08502C, iso_file("IDATA.BIN")[0x1A0B0:0x1F68C], "IDATA.BIN entries 14-15 in Sub Word RAM 2M at $8502C (field program)")]
    rows += main_loader_rows()
    out = astart_smc_images(iso_file("ASTART.BIN")) + astart_cmp_images(iso_file("ASTART.BIN"))
    for cpu, prefix, base, data, why in rows:
        if len(data) & 1:
            data = data[:-1]
        out.append({"cpu": cpu, "prefix": prefix, "base": base, "data": data, "roots": EVERY_WORD,
                    "source": why})
    return out


# ASTART self-modifying code (measured Dec 2, native stop sub=$14270 in Ruby's first talk, dump
# work/measure/stop2): a script interpreter writes the opcode of its next instruction:
#   lea $2E6E8,a0; adda.w d0,a0; movea.l (a0)+,a1; move.w (a0)+,d0; ori.w #C,d0;
#   move.w d0,<site>   (sites below, C per site).
# $2E6E8 = 16 operand slots (long address, word mode, word shift); the only writers ($14A20..
# $14B1E) store the mode as $1000 / $3000 / $2000 = the move size bits (byte / word / long).
# So every site holds (mode | C) with 3 possible modes: 3 variant images, each the ASTART bytes
# $14200-$14600 with all sites set to one size; roots = only the sites (guards are per entry,
# so any mix of sizes at run time is covered).
ASTART_SMC_SITES = {0x14214: 0x0E31, 0x14242: 0x0C31, 0x14270: 0x0E31, 0x1429C: 0x0C31,
                    0x142CC: 0x0E31, 0x142FC: 0x0C31, 0x1455C: 0x0386, 0x1458A: 0x0387,
                    0x145BA: 0x0387, 0x145EA: 0x0386}
ASTART_SMC_MODES = {"byte": 0x1000, "word": 0x3000, "long": 0x2000}


def astart_smc_images(astart: bytes) -> list[dict]:
    lo, hi = 0x14200, 0x14600
    for site, c in ASTART_SMC_SITES.items():   # writer ori.w #C,d0 + move.w d0,site shortly before
        w = site - 0x10000
        writer = bytes.fromhex("0040") + c.to_bytes(2, "big") + bytes.fromhex("33c0") + site.to_bytes(4, "big")
        if writer not in astart[w - 0x20:w] or astart[w:w + 2] != b"\0\0":
            die(f"ASTART self-modifying site ${site:X} is not as measured")
    out = []
    for name, mode in ASTART_SMC_MODES.items():
        data = bytearray(astart[lo - 0x10000:hi - 0x10000])
        for site, c in ASTART_SMC_SITES.items():
            data[site - lo:site - lo + 2] = (mode | c).to_bytes(2, "big")
        out.append({"cpu": "SUB", "prefix": f"lunar_astart_smc_{name}", "base": lo, "data": bytes(data),
                    "roots": sorted(ASTART_SMC_SITES),
                    "source": f"ASTART self-modifying opcode sites, move size = {name} (mode ${mode:04X} | C)"})
    return out


# Second self-modifying script command (measured Dec 2, native stop sub=$1150E, dump stop3):
#   $114FE move.b $6C(a6),$1150F   -> cmp.x (a0),d1  at $1150E: B210 / B250 / B290
#   $1151A move.b $6D(a6),$11532   -> move.x (a0),d2 at $11532: 1410 / 3410 / 2410
#   $11522 move.b $6A(a6),$11538   -> bcc.w at $11538: 6600 (bne) / 6700 (beq)
# Field writers ($13DE2-$13EA4): $6C = #$10/#$50/#$90, $6D = #$14/#$34/#$24 (byte/word/long),
# $6A = ((script byte & $80) rol 1) | $66. Disc bytes = word + beq (in lunar_astart already).
ASTART_CMP = {0x1150E: (0xB250, {"byte": 0xB210, "word": 0xB250, "long": 0xB290}),
              0x11532: (0x3410, {"byte": 0x1410, "word": 0x3410, "long": 0x2410})}
ASTART_CMP_BRANCH = (0x11538, 0x6700, 0x6600)


def astart_cmp_images(astart: bytes) -> list[dict]:
    lo, hi = 0x11500, 0x11540
    word = lambda pc: int.from_bytes(astart[pc - 0x10000:pc - 0x10000 + 2], "big")
    writers = (bytes.fromhex("13ee006c0001150f"), bytes.fromhex("13ee006d00011532"), bytes.fromhex("13ee006a00011538"))
    if any(w not in astart[0x14F0:0x1530] for w in writers) or \
            any(word(pc) != orig for pc, (orig, _) in ASTART_CMP.items()) or word(ASTART_CMP_BRANCH[0]) != ASTART_CMP_BRANCH[1]:
        die("ASTART compare-command self-modifying sites are not as measured")
    out = []
    for name in ("byte", "word", "long"):
        data = bytearray(astart[lo - 0x10000:hi - 0x10000])
        for pc, (_, variants) in ASTART_CMP.items():
            data[pc - lo:pc - lo + 2] = variants[name].to_bytes(2, "big")
        bpc, _, bne = ASTART_CMP_BRANCH
        data[bpc - lo:bpc - lo + 2] = bne.to_bytes(2, "big")
        out.append({"cpu": "SUB", "prefix": f"lunar_astart_cmp_{name}", "base": lo, "data": bytes(data),
                    "roots": sorted(list(ASTART_CMP) + [bpc]),
                    "source": f"ASTART compare command, size {name} + bne (self-modifying, $1150E/$11532/$11538)"})
    return out


# Main-program blocks on the disc (measured Dec 1, native1 MISS at $200000 ~frame 1812): a 120-byte
# loader that runs in Word RAM $200000 and copies the program behind it to Main RAM $FF8000:
#   move.l $FD08.w,$FFA000; move.l a7,$FFA004; ... lea +$1E(pc),a0 [41FA 001E]; lea +d(pc),a1
#   [43FA dddd]; suba.l a0,a1; ... lea $FF8000,a1; copy longs; jmp $FF8000.
# Found in L2DEMO.BIN +$3000 (cutscene player), C00A.BIN, M1A.GRP, M20.GRP. Scanned in every
# .BIN/.GRP file so per-scene copies are covered without playing to them; equal blocks deduped.
MAIN_LOADER_SIG = bytes.fromhex("23f8fd0800ffa00023cf00ffa004")
MAIN_LOADER_LEN = 0x78


def iso_listing() -> dict[str, tuple[int, int]]:
    import struct
    with TRACK01.open("rb") as f:
        def rd(lba, size):
            out = b""
            for i in range((size + 2047) // 2048):
                f.seek((lba + i) * 2352 + 16); out += f.read(2048)
            return out[:size]
        pvd = rd(16, 2048); root = pvd[156:190]
        data = rd(struct.unpack("<I", root[2:6])[0], struct.unpack("<I", root[10:14])[0]); i = 0; out = {}
        while i < len(data):
            l = data[i]
            if l == 0:
                i = (i // 2048 + 1) * 2048; continue
            rec = data[i:i + l]; n = rec[33:33 + rec[32]].decode(errors="replace").split(";")[0]
            if n not in ("\x00", "\x01"):
                out[n] = (struct.unpack("<I", rec[2:6])[0], struct.unpack("<I", rec[10:14])[0])
            i += l
    return out


def main_loader_rows() -> list[tuple]:
    rows, seen = [], set()
    for name in sorted(n for n in iso_listing() if n.endswith((".BIN", ".GRP"))):
        data = iso_file(name); at = data.find(MAIN_LOADER_SIG)
        while at >= 0:
            ld = data[at:at + MAIN_LOADER_LEN]
            a = ld.find(bytes.fromhex("41fa001e43fa"))
            if a < 0 or not ld.endswith(bytes.fromhex("4ef900ff8000")):
                die(f"{name}+${at:X}: Main loader signature without the expected lea/jmp")
            start = at + a + 2 + 0x1E
            end = at + a + 6 + int.from_bytes(ld[a + 6:a + 8], "big", signed=True)
            if not (start == at + MAIN_LOADER_LEN and start < end <= len(data)):
                die(f"{name}+${at:X}: Main loader copy range ${start:X}-${end:X} not as expected")
            prog = data[start:end]; key = hashlib.sha256(data[at:end]).hexdigest()[:10]
            if key not in seen:
                seen.add(key); tag = name.split(".")[0].lower()
                rows.append(("MAIN", f"lunar_ldr_{tag}_word", 0x200000, data[at:end],
                             f"{name}+${at:X}: Main loader + program in Word RAM ({end - at} B)"))
                rows.append(("MAIN", f"lunar_ldr_{tag}_ff8000", 0xFF8000, prog,
                             f"{name}+${start:X}-${end:X}: program copied to $FF8000 ({len(prog)} B)"))
            at = data.find(MAIN_LOADER_SIG, at + 1)
    return rows


def resident_capture_images() -> list[dict]:
    """Code copied into RAM once and then fixed: treated like a static file (every word is an
    entry), taken from one snapshot. Covers paths no capture exercised (e.g. a button pressed at
    the BIOS screen). Variables mixed into these areas only affect entries at those bytes.
      Sub BIOS $0000-$57FF: identical in all 158 post-boot snapshots (variables from $581C).
      BIOS CD-player Sub program $6000-$B7FF and BIOS extension $18000-$1FFFF while the BIOS
      screen runs (frames 0-~840): code identical between frames 165 and 300, only scattered
      variables differ."""
    out = []
    caps = GEN / "captures"
    rows = (("SUB", "lunar_sub_bios_resident", 0x0000, 0x5800, None,
             "Sub BIOS in PRG RAM after boot (identical in every post-boot snapshot)"),
            ("SUB", "lunar_sub_biosplayer_resident", 0x6000, 0xB800, "boot-early/frame-0300-sub-prg.bin",
             "BIOS CD-player Sub program while the BIOS screen runs"),
            ("SUB", "lunar_sub_biosext_resident", 0x18000, 0x20000, "boot-early/frame-0300-sub-prg.bin",
             "BIOS Sub extension while the BIOS screen runs"))
    for cpu, prefix, lo, hi, fixed, why in rows:
        if fixed:
            f = caps / fixed
            if not f.exists():
                print(f"warning: {prefix}: {fixed} not captured; skipped"); continue
            out.append({"cpu": cpu, "prefix": prefix, "base": lo, "data": f.read_bytes()[lo:hi],
                        "roots": EVERY_WORD, "source": f"{why}; {fixed}"})
            continue
        snaps = sorted(f for f in caps.glob("*/frame-*-sub-prg.bin")
                       if ".old" not in f.parent.name and int(f.name[6:-12]) >= 1200)
        if not snaps:
            continue
        images = {f.read_bytes()[lo:hi] for f in snaps}
        if len(images) != 1:
            print(f"warning: {prefix}: {len(images)} different post-boot images; using the latest snapshot")
        out.append({"cpu": cpu, "prefix": prefix, "base": lo, "data": snaps[-1].read_bytes()[lo:hi],
                    "roots": EVERY_WORD, "source": f"{why}; {len(snaps)} snapshots, {len(images)} distinct"})
    return out

def snapshot_modes(log: Path) -> dict[int, int]:
    import re
    modes = {}
    for m in re.finditer(r"snapshot frame=(\d+) .*?memory_mode=([0-9A-Fa-f]{2})", log.read_text(errors="replace")):
        modes[int(m[1])] = int(m[2], 16)
    return modes


def main_view(cap: Path, frame: int, mode: int, lo: int, hi: int) -> bytes | None:
    if lo >= 0xFF0000:
        ram = (cap / f"frame-{frame:04d}-main-ram.bin").read_bytes()
        return ram[lo - 0xFF0000:hi - 0xFF0000]
    word = (cap / f"frame-{frame:04d}-word-ram.bin").read_bytes()
    if not mode & MODE_1M:
        return word[lo - 0x200000:hi - 0x200000] if mode & RET else None
    bank = mode & RET
    out = bytearray()
    for a in range(lo, min(hi, 0x220000), 2):
        o = (a - 0x200000) & 0x1FFFE
        off = (o << 1) | (bank << 1)
        out += word[off:off + 2]
    return bytes(out)


def covered_static(statics: list[dict], cpu: str, pc: int, view: bytes, view_base: int) -> bool:
    """True when a static image guards this PC with exactly the bytes in the snapshot view."""
    for img in statics:
        n = img.get("guards", {}).get(pc)
        if img["cpu"] != cpu or n is None:
            continue
        o, v = pc - img["base"], pc - view_base
        if img["data"][o:o + n] == view[v:v + n]:
            return True
    return False


def window(view: bytes, v: int, n: int | None) -> bytes:
    return view[v:v + (n or 10)]


def dynamic_images(statics: list[dict], lengths) -> tuple[list[dict], dict]:
    """lengths(data, base) -> {pc: instruction bytes}, the generator's own decode of every word."""
    captures = GEN / "captures"
    found: dict[tuple, list] = {}
    stats = {"epochs": 0, "pcs": 0, "static": 0, "dynamic": 0, "unviewable": 0}
    for cap in sorted(p for p in captures.iterdir() if p.is_dir() and ".old" not in p.name):
        modes = snapshot_modes(cap / "probe.log")
        metas = [json.loads(m.read_text()) for m in sorted(cap.glob("floor-pc-roots-epoch-*.json"))]
        frames_seen = sorted(m["frame"] for m in metas if m["frame"] in modes and
                             (cap / f"frame-{m['frame']:04d}-main-ram.bin").exists())
        for info in metas:
            end = info["frame"]
            if end not in frames_seen:
                continue
            stats["epochs"] += 1
            k = frames_seen.index(end)
            # Code can be replaced inside an epoch (e.g. the BIOS CD-player Sub program at $6000+ is
            # overwritten by Vay's SP between two snapshots), so offer both the snapshot that ends the
            # epoch and the one that starts it. A PC already covered/merged is not duplicated.
            for frame in ([end, frames_seen[k - 1]] if k else [end]):
              for cpu, regions in (("MAIN", MAIN_DYNAMIC), ("SUB", SUB_DYNAMIC)):
                pcs = [int(x, 16) for x in (cap / info[f"{cpu.lower()}_file"]).read_text().split()]
                sub_prg = (cap / f"frame-{frame:04d}-sub-prg.bin").read_bytes() if cpu == "SUB" else None
                for lo, hi, tag in regions:
                    inside = sorted(pc for pc in pcs if lo <= pc < hi)
                    if not inside:
                        continue
                    if frame == end:
                        stats["pcs"] += len(inside)
                    if cpu == "MAIN":
                        view = main_view(cap, frame, modes[frame], lo, hi)
                        if view is None:
                            stats["unviewable"] += len(inside); continue
                        hi = lo + len(view)
                        inside = [pc for pc in inside if pc + 2 <= hi]
                    else:
                        view = sub_prg[lo:hi]
                    need = [pc for pc in inside if not covered_static(statics, cpu, pc, view, lo)]
                    if frame == end:
                        stats["static"] += len(inside) - len(need); stats["dynamic"] += len(need)
                    if not need:
                        continue
                    variants = found.setdefault((cpu, tag), [])
                    rest = []
                    for pc in need:
                        for var in variants:
                            o, n = pc - var["base"], var["lens"].get(pc)
                            if n and var["data"][o:o + n] == view[pc - lo:pc - lo + n]:
                                var["roots"].add(pc); var["from"].add(f"{cap.name}@{frame}"); break
                        else:
                            rest.append(pc)
                    if not rest:
                        continue
                    a = max(lo, (rest[0] - 0x100) & ~0xFF)
                    b = min(hi, (rest[-1] + 0x500) & ~0xFF)
                    data = view[a - lo:b - lo]
                    lens = lengths(data, a)
                    # PCs the new variant cannot decode (should not happen) keep a 10-byte window
                    variants.append({"cpu": cpu, "base": a, "data": data, "roots": set(rest), "lens": lens,
                                     "tag": tag, "from": {f"{cap.name}@{frame}"}})
    images = []
    for (cpu, tag), variants in sorted(found.items()):
        for img in sorted(variants, key=lambda v: (v["base"], min(v["from"]))):
            img["prefix"] = f"lunar_{cpu.lower()}_{tag}_{img['base']:06x}_{hashlib.sha256(img['data']).hexdigest()[:10]}"
            img["roots"] = sorted(img["roots"])
            img["source"] = "probe captures " + ", ".join(sorted(img["from"])[:4]) + (" ..." if len(img["from"]) > 4 else "")
            img["from"] = sorted(img["from"])
            img.pop("lens", None)
            images.append(img)
    # engine base names: first Main BIOS-vector variant and first Sub-BIOS PRG variant
    for cpu, tag, base_name in (("MAIN", "ram_vectors", "segacd_main_ram"), ("SUB", "prg_bios", "segacd_sub")):
        first = next((i for i in images if i["cpu"] == cpu and i["tag"] == tag), None)
        if first is None:
            die(f"no capture-derived {cpu} {tag} image for the engine base module {base_name}")
        first["prefix"] = base_name
    return images, stats


SUB_VECTOR_BASE, SUB_VECTOR_BYTES = 0x5F28, 0x60   # probe PROBE_SUB_VECTOR_BASE/_BYTES


def vector_change_images(existing: list[dict]) -> list[dict]:
    """Every distinct state of the Sub BIOS JMP table the probe recorded (one per change), as
    small modules whose roots are the JMP slots. Covers the in-between states while the BIOS
    rewrites the table (e.g. Vay at frame ~74, between the 5-frame snapshots)."""
    seen = {img["data"][SUB_VECTOR_BASE - img["base"]:SUB_VECTOR_BASE - img["base"] + SUB_VECTOR_BYTES]
            for img in existing if img["cpu"] == "SUB" and img["base"] <= SUB_VECTOR_BASE and
            SUB_VECTOR_BASE + SUB_VECTOR_BYTES <= img["base"] + len(img["data"])}
    out, states = [], {}
    for cap in sorted(p for p in (GEN / "captures").iterdir() if p.is_dir() and ".old" not in p.name):
        for f in sorted(cap.glob("sub-vector-changes-*.bin")):
            data = f.read_bytes()
            if len(data) != SUB_VECTOR_BYTES or data in seen:
                continue
            roots = [SUB_VECTOR_BASE + k for k in range(0, SUB_VECTOR_BYTES - 5, 6) if data[k:k + 2] == b"\x4e\xf9"]
            if roots:
                states.setdefault(data, {"roots": roots, "from": []})["from"].append(f"{cap.name}/{f.name}")
    # Main BIOS RAM jump table $FFFD00-$FFFDBF: every distinct state (probe patch, main-vector-state-*)
    main_states = {}
    for cap in sorted(p for p in (GEN / "captures").iterdir() if p.is_dir() and ".old" not in p.name):
        for f in sorted(cap.glob("main-vector-state-*.bin")):
            data = f.read_bytes()
            roots = [0xFFFD00 + k for k in range(0, len(data) - 5, 2) if data[k:k + 2] == b"\x4e\xf9"]
            if len(data) == 0xC0 and roots:
                main_states.setdefault(data, {"roots": roots, "from": []})["from"].append(f"{cap.name}/{f.name}")
    for data, st in main_states.items():
        out.append({"cpu": "MAIN", "prefix": f"lunar_main_vectors_fffd00_{hashlib.sha256(data).hexdigest()[:10]}",
                    "base": 0xFFFD00, "data": data, "roots": st["roots"], "tag": "vectors",
                    "source": "probe main-vector states " + ", ".join(st["from"][:3]) +
                              (" ..." if len(st["from"]) > 3 else ""), "from": st["from"]})
    for n, (data, st) in enumerate(states.items(), 1):
        out.append({"cpu": "SUB", "prefix": f"lunar_sub_vectors_5f28_{hashlib.sha256(data).hexdigest()[:10]}", "base": SUB_VECTOR_BASE,
                    "data": data, "roots": st["roots"], "tag": "vectors",
                    "source": "probe sub-vector-change states " + ", ".join(st["from"][:3]) +
                              (" ..." if len(st["from"]) > 3 else ""), "from": st["from"]})
    return out


def quiet_build(cmd: list[str]) -> None:
    """Run a build quietly, but show its last output lines if it fails."""
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    if r.returncode:
        print("\n".join(r.stdout.splitlines()[-40:]))
        die(f"build failed: {' '.join(cmd)}")


def stale_cache(build_dir: Path, source: Path) -> None:
    """A build tree configured from the old engine location (SonicCDRecomp/...) is removed."""
    cache = build_dir / "CMakeCache.txt"
    if not cache.exists():
        return
    m = re.search(r"^CMAKE_HOME_DIRECTORY:INTERNAL=(.*)$", cache.read_text(errors="replace"), re.M)
    if m and Path(m.group(1)).resolve() != source.resolve():
        print(f"  {build_dir} was configured from {m.group(1)}: starting it fresh")
        shutil.rmtree(build_dir)


def tool_build(jobs: int) -> tuple[Path, Path]:
    gen = ["-G", "Ninja"] if shutil.which("ninja") else []
    tools = ROOT / "build" / "tools"
    stale_cache(tools, ENGINE)
    if not (tools / "CMakeCache.txt").exists():
        subprocess.run(["cmake", "-S", str(ENGINE), "-B", str(tools), "-DCMAKE_BUILD_TYPE=Release",
                        "-DBUILD_TESTING=OFF", *gen], check=True)
    quiet_build(["cmake", "--build", str(tools), "--parallel", str(jobs), "--target",
                 "segacd_module_recompiler", "segacd_bios_floor_probe"])
    z80b = ROOT / "build" / "z80-frontend"
    stale_cache(z80b, Z80_FRONTEND / "recompiler")
    if not (z80b / "CMakeCache.txt").exists():
        subprocess.run(["cmake", "-S", str(Z80_FRONTEND / "recompiler"), "-B", str(z80b), "-DCMAKE_BUILD_TYPE=Release",
                        f"-DRECOMP_SHARED_CORE_ROOT={GENESIS / 'external'}", *gen], check=True)
    quiet_build(["cmake", "--build", str(z80b), "--parallel", str(jobs), "--target", "SmsRecomp"])
    def exe(d, name):
        hits = [p for p in d.rglob(name) if p.is_file() and os.access(p, os.X_OK)]
        if not hits:
            die(f"{name} was not built under {d}")
        return hits[0]
    return exe(tools, "segacd_module_recompiler"), exe(z80b, "SmsRecomp")


GENERATOR_SHA = [""]


def gen_catalog(img: dict, root: Path, recompiler: Path, env: dict, m68k_catalog, audit: bool = True) -> dict:
    d = root / img["prefix"]; cat = d / "catalog"
    roots = (list(range(img["base"], img["base"] + len(img["data"]) - 1, 2)) if img["roots"] == EVERY_WORD
             else img["roots"])
    key = {"image_sha256": hashlib.sha256(img["data"]).hexdigest(), "base": img["base"],
           "roots_sha256": hashlib.sha256(",".join(map(str, roots)).encode()).hexdigest(),
           "generator_sha256": GENERATOR_SHA[0], "audit": audit}
    if (d / "record.json").exists():
        old = json.loads((d / "record.json").read_text())
        if old.get("key") == key and not old.get("problem") and (cat / f"{img['prefix']}_module.c").exists():
            old["guards"] = {int(k): v for k, v in old.get("guards", {}).items()}
            old["reused"] = True
            return old        # unchanged: files untouched, so the build does not recompile them
    shutil.rmtree(d, ignore_errors=True)
    cat.mkdir(parents=True)
    (d / "owned-image.bin").write_bytes(img["data"])
    (d / "roots.txt").write_text("".join(f"0x{pc:06X}\n" for pc in roots))
    cmd = [str(recompiler), str(d / "owned-image.bin"), str(cat), img["prefix"], hex(img["base"]),
           "--entries-file", str(d / "roots.txt")]
    with (d / "generator.log").open("wb") as log:
        rc = subprocess.run(cmd, env=env, stdout=log, stderr=subprocess.STDOUT).returncode
    problem = f"generator exit {rc} (see {d / 'generator.log'})" if rc else None
    if not problem and audit:
        rows = m68k_catalog.read_coverage(cat / f"{img['prefix']}_coverage.csv")
        fails = m68k_catalog.validate_coverage_rows(img["data"], img["base"], rows)
        audit = m68k_catalog.audit_module(img["data"], img["base"], cat / f"{img['prefix']}_module.c", rows, img["prefix"])
        unsupported = sum(1 for row in rows if row["kind"] == "unsupported")
        if fails or audit["failures"] or unsupported:
            problem = f"audit: {len(fails)} coverage, {len(audit['failures'])} module, {unsupported} unsupported"
    guards = {}
    if not problem:
        import re
        for m in m68k_catalog._MODULE_ENTRY.finditer((cat / f"{img['prefix']}_module.c").read_text()):
            guards[int(m[1], 16)] = 2 * int(m[3])
    rec = {"cpu": img["cpu"], "prefix": img["prefix"], "load_base": img["base"], "bytes": len(img["data"]),
           "source": img["source"], "image_sha256": key["image_sha256"],
           "roots": "every-word" if img["roots"] == EVERY_WORD else len(roots), "catalog": str(cat),
           "problem": problem, "guards": guards, "key": key}
    (d / "record.json").write_text(json.dumps(rec) + "\n")
    return rec


def generate(args) -> None:
    r = load_recipe(); check_inputs(r)
    sys.path.insert(0, str(ENGINE / "tools" / "segacd"))
    import m68k_catalog, z80_native_generate
    recompiler, smsrecomp = tool_build(args.jobs)
    env = {k: v for k, v in os.environ.items() if not k.startswith("SEGACD_PROBE_")}
    GENERATOR_SHA[0] = sha_file(recompiler)
    out = GEN / ("plan" if args.plan_only else "catalogs")
    out.mkdir(parents=True, exist_ok=True)    # persistent: unchanged modules are reused in place
    statics = static_images(BIOS.read_bytes()) + resident_capture_images()
    records, failed = [], []
    for img in statics:
        rec = gen_catalog(img, out / "m68k", recompiler, env, m68k_catalog)
        img["guards"] = rec["guards"]
        (failed if rec["problem"] else records).append(rec)
        print(f"static {img['prefix']}: {rec['problem'] or 'ok'} ({len(rec['guards'])} guarded entries)"
              f"{' (reused)' if rec.get('reused') else ''}", flush=True)
    probe_dir = GEN / "length-probe"; shutil.rmtree(probe_dir, ignore_errors=True); probe_dir.mkdir()
    counter = [0]
    def lengths(data: bytes, base: int) -> dict:
        counter[0] += 1
        img = {"cpu": "?", "prefix": f"lenprobe_{counter[0]:04d}", "base": base, "data": data,
               "roots": EVERY_WORD, "source": "decode only"}
        rec = gen_catalog(img, probe_dir, recompiler, env, m68k_catalog, audit=False)
        shutil.rmtree(probe_dir / img["prefix"], ignore_errors=True)
        return rec["guards"]
    dynamics, stats = dynamic_images(statics, lengths)
    shutil.rmtree(probe_dir, ignore_errors=True)
    vectors = vector_change_images(dynamics)
    print(f"JMP-table states: {sum(v['cpu'] == 'SUB' for v in vectors)} Sub, {sum(v['cpu'] == 'MAIN' for v in vectors)} Main modules")
    dynamics += vectors
    print(f"executed PCs (per epoch): {stats['pcs']}, covered by static images {stats['static']}, "
          f"capture-derived {stats['dynamic']}, unviewable {stats['unviewable']}")
    for img in dynamics:
        print(f"  {img['cpu']:4} {img['prefix']:40} ${img['base']:06X} {len(img['data']):7} B  {len(img['roots'])} roots  {img['source']}")
    print(f"{len(statics)} static + {len(dynamics)} capture-derived images")
    if args.plan_only:
        return
    reused = 0
    for k, img in enumerate(dynamics, 1):
        rec = gen_catalog(img, out / "m68k", recompiler, env, m68k_catalog)
        (failed if rec["problem"] else records).append(rec)
        reused += bool(rec.get("reused"))
        if not rec.get("reused") or rec["problem"]:
            print(f"[{k}/{len(dynamics)}] {img['prefix']}: {rec['problem'] or 'ok'}", flush=True)
    print(f"capture-derived: {len(dynamics) - reused} generated, {reused} reused unchanged")
    keep = {rec["prefix"] for rec in records + failed}
    for d in sorted((out / "m68k").iterdir()):
        if d.name not in keep:
            shutil.rmtree(d, ignore_errors=True)   # stale module from an earlier plan
    for rec in records + failed:
        rec.pop("guards", None); rec.pop("key", None)
    # Z80: up to 8 distinct sound-RAM snapshots, spread over the captures
    z80 = {}
    for f in sorted((GEN / "captures").glob("*/frame-*-z80-ram.bin")):
        if ".old" in f.parent.name:
            continue
        data = f.read_bytes()
        if len(data) == 0x2000:
            z80.setdefault(hashlib.sha256(data).hexdigest(), f)
    # power-on states first (the Z80 runs from RAM before any driver exists), then spread the rest
    early = [(h, p) for h, p in z80.items() if p.parent.name.startswith("z80")]
    later = [(h, p) for h, p in z80.items() if not p.parent.name.startswith("z80")]
    room = z80_native_generate.MAX_VARIANTS - min(len(early), 3)
    early = early[:z80_native_generate.MAX_VARIANTS - min(len(later), room)]
    room = z80_native_generate.MAX_VARIANTS - len(early)
    if len(later) > room:
        step = len(later) / room
        later = [later[int(i * step)] for i in range(room)]
    picks = early + later
    # Lunar's Z80 driver (M62C.COM) patches its own "ld iy,($00xx)" at $0397 (operand byte $0399 =
    # $87 + 2*k, 16-entry jump table; measured Dec 2, stop miss=$0397 while saving). With
    # patches/z80-recomp-core-live-index.patch the recompiler reads that operand live when it sees
    # two same-shape forms: keep one real driver snapshot ($87) and add a synthetic copy ($89).
    m62c = iso_file("M62C.COM")
    if m62c[0x397:0x39B] != bytes.fromhex("fd2a8700"):
        die("M62C.COM at $0397 is not ld iy,($0087) as measured")
    driver = [(h, p) for h, p in z80.items() if p.read_bytes()[:len(m62c)] == m62c]
    if not driver:
        die("no captured Z80 snapshot holds the M62C driver (needed for the $0397 live operand)")
    if driver[0] not in picks:
        picks[-1] = driver[0]
    picks = picks[:z80_native_generate.MAX_VARIANTS]          # base + variants: room for the synthetic one
    if driver[0] not in picks:
        picks[-1] = driver[0]
    synth = bytearray(driver[0][1].read_bytes()); synth[0x399] = 0x89
    synth_path = GEN / "z80-synth" / "m62c_0399_89.bin"; synth_path.parent.mkdir(parents=True, exist_ok=True)
    synth_path.write_bytes(bytes(synth))
    picks.append((hashlib.sha256(bytes(synth)).hexdigest(), synth_path))
    print(f"Z80 sources: {len(early)} power-on + {len(later)} in-game of {len(z80)} distinct snapshots"
          f" (+ synthetic $0399 operand variant; driver snapshot {driver[0][1].parent.name}/{driver[0][1].name})")
    z80_rows = [{"path": str(p), "sha256": h} for h, p in picks]
    z80_key = {"sources": sorted(h for h, _ in picks), "generator_sha256": sha_file(smsrecomp)}
    z80_out = out / "z80"
    old_key = json.loads((out / "z80-key.json").read_text()) if (out / "z80-key.json").exists() else None
    if old_key == z80_key and (z80_out / "seed" / "generated" / "sonic_cd_z80_step.c").exists():
        z80_dir = z80_out / "seed" / "generated"
        print("Z80 catalog reused unchanged")
    else:
        shutil.rmtree(z80_out, ignore_errors=True)
        z80_manifest = z80_native_generate.generate(z80_rows, smsrecomp, z80_out, env)
        z80_dir = Path(z80_manifest["generated"]["c"]["path"]).parent
        (out / "z80-key.json").write_text(json.dumps(z80_key) + "\n")
    print(f"Z80: {len(z80)} distinct snapshots, generated from {len(z80_rows)} -> {z80_dir}")
    # build-phase inputs
    base = {"segacd_bios": "SEGACD_BIOS_PROBE_MODULE_DIR", "segacd_main_ram": "SEGACD_BIOS_PROBE_RAM_MODULE_DIR",
            "segacd_sub": "SEGACD_BIOS_PROBE_SUB_MODULE_DIR", "segacd_boot_main": "SEGACD_BIOS_PROBE_BOOT_MAIN_MODULE_DIR",
            "segacd_boot_sub": "SEGACD_BIOS_PROBE_BOOT_SUB_MODULE_DIR"}
    by = {rec["prefix"]: rec for rec in records}
    missing = [p for p in ("segacd_bios", "segacd_main_ram", "segacd_sub") if p not in by]
    lines = ["# Generated by tools/lunar_generate.py generate; regenerate instead of editing.",
             'set(SEGACD_BUILD_NATIVE_RUNNER ON CACHE BOOL "" FORCE)',
             f'set(SEGACD_BIOS_PROBE_Z80_MODULE_DIR "{z80_dir.as_posix()}" CACHE PATH "" FORCE)',
             'set(SEGACD_BIOS_PROBE_SUB_PATCH_MODULE_DIR "" CACHE PATH "" FORCE)']
    for prefix, var in base.items():
        val = by[prefix]["catalog"] if prefix in by else ""
        lines.append(f'set({var} "{Path(val).as_posix() if val else ""}" CACHE PATH "" FORCE)')
    for cpu in ("MAIN", "SUB"):
        pairs = [f"{Path(rec['catalog']).as_posix()}|{rec['prefix']}" for rec in records
                 if rec["cpu"] == cpu and rec["prefix"] not in base]
        lines.append(f'set(SEGACD_BIOS_PROBE_EXTRA_{cpu}_MODULES "{";".join(pairs)}" CACHE STRING "" FORCE)')
    cache_text = "\n".join(lines) + "\n"
    cache_path = out / "lunar-native-initial-cache.cmake"
    if not cache_path.exists() or cache_path.read_text() != cache_text:
        cache_path.write_text(cache_text)
    (out / "images.json").write_text(json.dumps({"generated": records, "failed": failed, "stats": stats,
                                                 "z80_sources": z80_rows, "z80_dir": str(z80_dir)}, indent=1) + "\n")
    print(f"\n{len(records)} catalogs ok, {len(failed)} failed; Z80 ok")
    for rec in failed:
        print(f"  FAILED {rec['prefix']}: {rec['problem']}")
    if missing:
        die(f"engine base catalogs missing: {missing}")
    print(f"build inputs: {out / 'lunar-native-initial-cache.cmake'}")


def build(args) -> None:
    cache = GEN / "catalogs" / "lunar-native-initial-cache.cmake"
    if not cache.is_file():
        die("no generated catalogs; run the generate phase first")
    out = ROOT / "build" / "native"
    gen = ["-G", "Ninja"] if shutil.which("ninja") and not (out / "CMakeCache.txt").exists() else []
    ipo = "AUTO" if args.release else "OFF"   # link-time optimization only for release builds
    subprocess.run(["cmake", "-S", str(ROOT), "-B", str(out), "-C", str(cache), "-DCMAKE_BUILD_TYPE=Release",
                    f"-DGENESIS_NATIVE_IPO={ipo}", f"-DSEGACD_ENGINE_ROOT={ENGINE}", "-Wno-dev", *gen], check=True)
    subprocess.run(["cmake", "--build", str(out), "--parallel", str(args.jobs), "--target", "LunarRecomp"], check=True)
    exe = next((p for p in out.rglob("LunarRecomp") if p.is_file() and os.access(p, os.X_OK)), None)
    if not exe:
        die("LunarRecomp executable not found after the build")
    print(f"\nbuilt {exe}\nrun:  {exe} --bios '{BIOS}' --disc '{DISC}'")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="phase", required=True)
    c = sub.add_parser("capture"); c.add_argument("--only", nargs="*"); c.add_argument("--force", action="store_true")
    sub.add_parser("analyze")
    g = sub.add_parser("generate"); g.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    g.add_argument("--plan-only", action="store_true", help="list the images, generate nothing")
    b = sub.add_parser("build"); b.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    b.add_argument("--release", action="store_true", help="link-time optimization on (slow link)")
    args = ap.parse_args()
    {"capture": capture, "analyze": analyze, "generate": generate, "build": build}[args.phase](args)


if __name__ == "__main__":
    main()
