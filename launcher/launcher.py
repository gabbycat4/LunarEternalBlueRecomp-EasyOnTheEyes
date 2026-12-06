#!/usr/bin/env python3
"""Portable Linux launcher for a Sega CD native recomp (Lunar: Eternal Blue; reusable for other games).

First run: asks for the Sega CD BIOS and the game disc (.cue of a cue/bin rip) with the desktop's
file picker (Zenity or KDialog), checks the BIOS, converts the disc once to the runner's SGCD
format (bundled tools/segacd/disc_image.py) into a cache, seeds an empty BIOS-formatted backup
RAM, then starts the game. Later runs reuse the remembered files. All user data stays in
userdata/ next to the AppImage: settings, saves, converted disc, log.

Adapted from SonicCDRecomp's launcher/SonicCD.py (Matthew Stanley, PolyForm Noncommercial 1.0.0).
For another game, copy this file and edit only the GAME block below."""
from __future__ import annotations
import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

# ------------------------------------------------------------------ GAME (edit per game)
GAME = {
    "title": "Lunar: Eternal Blue",
    "version": "0.1.0",
    "binary": "LunarRecomp",                    # native runner next to this file
    "settings": "lunar-settings.ini",
    "backup": "lunar.brm",
    "log": "Lunar.log",
    # Accepted BIOS dumps (SHA-256 -> name). The native code is built for exactly these.
    "bios": {
        "807384678ef259494d943eddb6954dfc7069693d0dde0c424e2028488d88e81a":
            "Sega CD (USA) Model 1 BIOS v1.10",
    },
    "bios_hint": "Sega CD (USA) Model 1 BIOS v1.10 (CRC32 C6D10268)",
    "disc_hint": "Lunar: Eternal Blue (USA), the .cue file of a cue/bin rip",
    "default_settings": "fullscreen=0\nwindow_scale=3\nlinear_filter=0\naudio_enabled=1\nvolume=100\nview_mode=0\n",
}
# ------------------------------------------------------------------------------------------

SCHEMA = "SegaCDLauncherConfig1"
CACHE_SCHEMA = "SegaCDCueCache1"
TITLE = GAME["title"]


def file_hash(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def atomic_json(path: Path, value: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8", dir=path.parent,
                                         prefix=path.name + ".", suffix=".tmp", delete=False) as stream:
            temporary = Path(stream.name)
            json.dump(value, stream, indent=2); stream.write("\n"); stream.flush(); os.fsync(stream.fileno())
        os.replace(temporary, path)
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def load_config(path: Path) -> dict:
    if not path.exists():
        return {"schema": SCHEMA, "bios_path": None, "disc_path": None}
    config = json.loads(path.read_text(encoding="utf-8-sig"))
    if not isinstance(config, dict) or config.get("schema") != SCHEMA:
        raise ValueError(f"Unsupported input configuration: {path}")
    for key in ("bios_path", "disc_path"):
        if config.get(key) is not None and not isinstance(config[key], str):
            raise ValueError(f"Invalid {key} in input configuration: {path}")
    return config


def dialog(kind: str, text: str, env: dict | None) -> None:
    """kind: info or error. Falls back to stderr when no dialog tool exists."""
    print(f"{TITLE}: {text}", file=sys.stderr)
    if shutil.which("zenity"):
        subprocess.run(["zenity", f"--{kind}", "--title", TITLE, "--no-wrap", "--text", text], env=env)
    elif shutil.which("kdialog"):
        subprocess.run(["kdialog", "--title", TITLE, "--error" if kind == "error" else "--msgbox", text], env=env)


def select_file(title: str, env: dict | None, filters: str) -> Path:
    if shutil.which("zenity"):
        command = ["zenity", "--file-selection", "--title", title, "--file-filter", filters, "--file-filter", "All files | *"]
    elif shutil.which("kdialog"):
        command = ["kdialog", "--title", title, "--getopenfilename", str(Path.home()), filters.split("|")[-1].strip()]
    else:
        raise ValueError("Choosing files needs Zenity or KDialog; or start with --bios PATH --disc PATH.")
    selected = subprocess.run(command, capture_output=True, text=True, env=env)
    if selected.returncode or not selected.stdout.strip():
        raise ValueError("No file chosen.")
    return Path(selected.stdout.rstrip("\r\n")).resolve(strict=True)


def check_bios(bios: Path) -> None:
    digest = file_hash(bios)
    if digest not in GAME["bios"]:
        raise ValueError(f"This BIOS file is not the one this build needs.\n\nNeeded: {GAME['bios_hint']}\n"
                         f"Chosen: {bios.name} (SHA-256 {digest[:16]}...)")


def inspect_cue(converter: Path, cue: Path, env: dict) -> dict:
    output = subprocess.check_output([sys.executable, str(converter), "inspect-cue", str(cue)], env=env, text=True)
    value = json.loads(output)
    if value.get("schema") != "SGCDCueSourceIdentity1":
        raise ValueError("Unexpected CUE inspection format.")
    return value


def prepare_disc(disc: Path, data: Path, converter: Path, env: dict, expected_image: dict) -> Path:
    expected_image.clear()
    disc = disc.resolve(strict=True)
    if disc.suffix.lower() == ".sgcd":
        return disc
    if disc.suffix.lower() != ".cue":
        raise ValueError(f"Choose the disc's .cue file.\n\nNeeded: {GAME['disc_hint']}")
    identity = inspect_cue(converter, disc, env)
    key = hashlib.sha256(json.dumps(identity, sort_keys=True, separators=(",", ":")).encode()).hexdigest()
    directory = data / "disc"; directory.mkdir(exist_ok=True)
    output = directory / f"owned-{key}.sgcd"; manifest = output.with_suffix(".json")
    if output.exists() or manifest.exists():
        if not output.is_file() or not manifest.is_file():
            raise ValueError("Incomplete converted-disc cache; delete userdata/disc and start again.")
        saved = json.loads(manifest.read_text())
        digest = saved.get("sgcd_sha256")
        if (saved.get("schema") != CACHE_SCHEMA or saved.get("source_identity") != identity or
                not isinstance(digest, str) or not re.fullmatch(r"[0-9a-fA-F]{64}", digest)):
            raise ValueError("The converted disc no longer matches; delete userdata/disc and start again.")
        expected_image["sha256"] = digest.lower()   # the runner verifies image and payload itself
        return output
    dialog("info", "Converting your disc for the first time.\nThis takes a moment and only happens once.", env)
    temporary = output.with_suffix(".partial.sgcd")
    try:
        subprocess.run([sys.executable, str(converter), str(disc), str(temporary)], env=env, check=True)
        if inspect_cue(converter, disc, env) != identity:
            raise ValueError("The disc files changed during conversion; result rejected.")
        digest = file_hash(temporary)
        os.replace(temporary, output)
        atomic_json(manifest, {"schema": CACHE_SCHEMA, "source_identity": identity, "sgcd_sha256": digest})
    finally:
        temporary.unlink(missing_ok=True)
    return output


def seed_profile(data: Path, payload: Path) -> tuple[Path, Path]:
    data.mkdir(parents=True, exist_ok=True)
    settings = data / GAME["settings"]; backup = data / GAME["backup"]
    if not settings.exists():
        with settings.open("x", encoding="ascii") as stream:
            stream.write(GAME["default_settings"])
    seed = payload / "seed" / "blank.brm"
    if not backup.exists() and seed.is_file():
        if seed.stat().st_size != 8192:
            raise ValueError("Invalid empty backup-RAM seed.")
        with backup.open("xb") as stream:
            stream.write(seed.read_bytes())
    return settings, backup


def run(args: argparse.Namespace) -> int:
    payload = Path(os.environ.get("SEGACD_LAUNCHER_PAYLOAD_ROOT", Path(__file__).resolve().parent)).resolve()
    package = Path(os.environ.get("SEGACD_LAUNCHER_PACKAGE_HOME", payload)).resolve()
    data = (args.data_root or package / "userdata").resolve()
    data.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    for key, relative in {"TMPDIR": "temp", "XDG_CACHE_HOME": "xdg/cache", "PYTHONPYCACHEPREFIX": "python-cache"}.items():
        directory = data / relative; directory.mkdir(parents=True, exist_ok=True); env[key] = str(directory)
    # Dialogs and the converter use host libraries; only the game gets the bundled library path.
    env.pop("LD_LIBRARY_PATH", None); env.pop("LD_PRELOAD", None)
    try:
        config_path = data / "launcher-config.json"; config = load_config(config_path)
        bios = args.bios or (Path(config["bios_path"]) if config.get("bios_path") else None)
        disc = args.disc or (Path(config["disc_path"]) if config.get("disc_path") else None)
        if bios is None or not bios.is_file():
            bios = select_file(f"{TITLE}: choose your Sega CD BIOS ({GAME['bios_hint']})", env,
                               "BIOS | *.bin *.BIN *.md *.rom")
        bios = bios.resolve(strict=True)
        check_bios(bios)
        if disc is None or not disc.is_file():
            disc = select_file(f"{TITLE}: choose your disc ({GAME['disc_hint']})", env, "Disc | *.cue *.CUE *.sgcd")
        disc = disc.resolve(strict=True)
        expected_image: dict = {}
        converted = prepare_disc(disc, data, payload / "tools/segacd/disc_image.py", env, expected_image)
        config.update(bios_path=str(bios), disc_path=str(disc)); atomic_json(config_path, config)
        settings, backup = seed_profile(data, payload)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        dialog("error", str(error), env)
        return 1
    binary = payload / GAME["binary"]
    if not binary.is_file():
        dialog("error", f"Game program missing: {binary}", env); return 1
    native_env = env.copy()
    native_env.pop("SEGACD_LAUNCHER_HOST_PRELOAD", None)
    preload = os.environ.get("SEGACD_LAUNCHER_HOST_PRELOAD") or os.environ.get("LD_PRELOAD")
    if preload:                                   # e.g. MangoHud: the game gets it back
        native_env["LD_PRELOAD"] = preload
    if args.mute:
        native_env["SDL_AUDIODRIVER"] = "dummy"
    libraries = payload.parent / "lib"
    if libraries.is_dir():
        native_env["LD_LIBRARY_PATH"] = str(libraries)
    arguments = [str(binary), "--bios", str(bios), "--disc", str(converted),
                 "--backup", str(backup), "--settings", str(settings)]
    if expected_image:
        arguments += ["--disc-image-sha256", expected_image["sha256"]]
    if args.mute:
        arguments.append("--mute")
    arguments.extend(args.runner_args[1:] if args.runner_args[:1] == ["--"] else args.runner_args)
    logs = data / "logs"; logs.mkdir(exist_ok=True)
    log_path = logs / GAME["log"]
    with log_path.open("wb") as log:
        code = subprocess.run(arguments, cwd=data, env=native_env, stdout=log, stderr=subprocess.STDOUT).returncode
    if code not in (0,):
        tail = log_path.read_text(errors="replace").strip().splitlines()[-6:]
        dialog("error", f"The game stopped (code {code}). Last lines of {log_path}:\n\n" + "\n".join(tail), env)
    return code


def main() -> int:
    parser = argparse.ArgumentParser(description=f"{TITLE} {GAME['version']}")
    parser.add_argument("--bios", type=Path, help="Sega CD BIOS file (skips the file picker)")
    parser.add_argument("--disc", type=Path, help="disc .cue (or a converted .sgcd)")
    parser.add_argument("--data-root", type=Path, help="user data folder (default: userdata/ next to the AppImage)")
    parser.add_argument("--mute", action="store_true")
    parser.add_argument("--version", action="version", version=f"{TITLE} {GAME['version']}")
    parser.add_argument("runner_args", nargs=argparse.REMAINDER, help="passed to the game, after --")
    return run(parser.parse_args())


if __name__ == "__main__":
    raise SystemExit(main())
