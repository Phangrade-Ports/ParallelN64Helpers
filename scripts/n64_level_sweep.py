#!/usr/bin/env python3
"""n64_level_sweep.py - Mandatory full-level sweep runner & 4:3 collage builder for n64llr.

Features:
- Drives a manifest of N64 levels/scenes silently & headlessly (SDL_AUDIODRIVER=dummy).
- Optionally invokes n64llr PR #316's strict paraLLEl-RDP QASNAP01 replay oracle per scene.
- Resizes raw 640x240 VI captures to proper 4:3 (640x480) for human-readable collages
  while keeping raw RGBA/PNG bytes untouched for byte-exact SHA-256 parity checks.
- Uses plain ASCII labels only (no Windows cp1252 mojibake).
- Enforces full-sweep completion: exits non-zero if any required scene is FAILED or BLOCKED.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path
from typing import Any

try:
    from PIL import Image, ImageChops, ImageDraw, ImageFont
except ImportError:
    Image = ImageChops = ImageDraw = ImageFont = None  # type: ignore


PANEL_W = 640
PANEL_H = 480  # Proper 4:3 display height for raw 640x240 N64 VI buffers
ROW_HEADER_H = 28
BLOCKED_ROW_H = 48  # Compact 1-line banner height (44-56 px) for BLOCKED scenes
PAD = 12
BG = (18, 22, 28)
HDR_BG = (28, 34, 44)
BLOCKED_BG = (30, 34, 42)
TEXT_FG = (235, 240, 245)
OK_FG = (90, 220, 130)
WARN_FG = (240, 190, 70)
FAIL_FG = (240, 95, 95)


def ascii_only(text: str) -> str:
    return text.encode("ascii", "replace").decode("ascii")


def truncate_to_width(draw: "ImageDraw.ImageDraw", text: str, font: Any, max_w: int) -> str:
    clean = " ".join(ascii_only(text).splitlines())
    if draw.textlength(clean, font=font) <= max_w:
        return clean
    ellipsis = "..."
    if draw.textlength(ellipsis, font=font) >= max_w:
        return ""
    lo, hi = 0, len(clean)
    while lo < hi:
        mid = (lo + hi + 1) // 2
        if draw.textlength(clean[:mid].rstrip() + ellipsis, font=font) <= max_w:
            lo = mid
        else:
            hi = mid - 1
    return clean[:lo].rstrip() + ellipsis


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def load_frame(path: Path, raw_w: int = 640, raw_h: int = 240) -> "Image.Image":
    if Image is None:
        raise RuntimeError("Pillow is required for collage generation: pip install pillow")
    if path.suffix.lower() == ".rgba":
        data = path.read_bytes()
        expected = raw_w * raw_h * 4
        if len(data) != expected:
            raise ValueError(f"{path}: expected {expected} RGBA bytes, got {len(data)}")
        img = Image.frombytes("RGBA", (raw_w, raw_h), data).convert("RGB")
    else:
        img = Image.open(path).convert("RGB")
    # Display at proper 4:3 aspect ratio (e.g. 640x240 -> 640x480)
    if img.size != (PANEL_W, PANEL_H):
        img = img.resize((PANEL_W, PANEL_H), Image.Resampling.BILINEAR)
    return img


def render_collage(rows: list[dict[str, Any]], out_png: Path, title: str) -> None:
    if Image is None:
        raise RuntimeError("Pillow is required for collage generation: pip install pillow")
    if not rows:
        return
    cols = 3  # NATIVE | ORACLE | DIFF
    total_w = PAD + cols * (PANEL_W + PAD)
    top_h = 56
    panel_row_h = ROW_HEADER_H + PANEL_H + PAD
    blocked_row_h = BLOCKED_ROW_H + PAD
    row_heights = [
        blocked_row_h if r.get("status") == "BLOCKED" else panel_row_h
        for r in rows
    ]
    total_h = top_h + sum(row_heights) + PAD
    canvas = Image.new("RGB", (total_w, total_h), BG)
    draw = ImageDraw.Draw(canvas)
    font = ImageFont.load_default()

    draw.rectangle([0, 0, total_w, top_h - 4], fill=HDR_BG)
    draw.text((PAD, 10), ascii_only(title), fill=TEXT_FG, font=font)
    draw.text(
        (PAD, 30),
        ascii_only(
            "PASS/FAIL panels scaled to 4:3 (640x480); BLOCKED scenes shown as compact banners; "
            "parity hashes computed on raw VI bytes."
        ),
        fill=(170, 185, 200),
        font=font,
    )

    y = top_h
    for r in rows:
        status = r.get("status", "UNKNOWN")
        if status == "BLOCKED":
            reason = str(r.get("reason") or "no reason specified")
            raw_label = f"[BLOCKED] {r['id']} - {r.get('name', '')} | {reason}"
            draw.rectangle(
                [PAD, y, total_w - PAD, y + BLOCKED_ROW_H],
                fill=BLOCKED_BG,
                outline=WARN_FG,
                width=2,
            )
            draw.rectangle(
                [PAD, y, PAD + 6, y + BLOCKED_ROW_H],
                fill=WARN_FG,
            )
            text_x = PAD + 16
            max_text_w = (total_w - PAD - 16) - text_x
            banner_txt = truncate_to_width(draw, raw_label, font, max_text_w)
            bbox = draw.textbbox((0, 0), banner_txt, font=font)
            text_h = bbox[3] - bbox[1]
            text_y = y + (BLOCKED_ROW_H - text_h) // 2 - bbox[1]
            draw.text((text_x, text_y), banner_txt, fill=WARN_FG, font=font)
            y += blocked_row_h
            continue

        col = OK_FG if status == "PASS" else FAIL_FG
        hdr = ascii_only(
            f"[{status}] {r['id']} - {r.get('name', '')} | "
            f"MAE={r.get('rgb_mae', 'n/a')} SSIM={r.get('ssim', 'n/a')} "
            f"pkts={r.get('rdp_packets', 'n/a')}"
        )
        draw.rectangle([PAD, y, total_w - PAD, y + ROW_HEADER_H - 2], fill=HDR_BG)
        draw.text((PAD + 8, y + 7), hdr, fill=col, font=font)
        py = y + ROW_HEADER_H

        nat_p = Path(r["native_frame"]) if r.get("native_frame") else None
        ora_p = Path(r["oracle_frame"]) if r.get("oracle_frame") else None
        raw_w = int(r.get("raw_width", 640))
        raw_h = int(r.get("raw_height", 240))

        nat_img = load_frame(nat_p, raw_w, raw_h) if (nat_p and nat_p.exists()) else None
        ora_img = load_frame(ora_p, raw_w, raw_h) if (ora_p and ora_p.exists()) else None

        if nat_img:
            canvas.paste(nat_img, (PAD, py))
        else:
            draw.rectangle([PAD, py, PAD + PANEL_W, py + PANEL_H], fill=(35, 35, 42))
            draw.text((PAD + 16, py + 16), "NO NATIVE FRAME", fill=FAIL_FG, font=font)

        ox = PAD + PANEL_W + PAD
        if ora_img:
            canvas.paste(ora_img, (ox, py))
        else:
            draw.rectangle([ox, py, ox + PANEL_W, py + PANEL_H], fill=(35, 35, 42))
            draw.text((ox + 16, py + 16), "NO ORACLE FRAME", fill=WARN_FG, font=font)

        dx = ox + PANEL_W + PAD
        draw.rectangle([dx, py, dx + PANEL_W, py + PANEL_H], fill=(10, 14, 18))
        if nat_img and ora_img:
            if r.get("pixel_identical"):
                draw.text(
                    (dx + 40, py + PANEL_H // 2 - 8),
                    "EXACT MATCH: RGB MAE = 0.0000 | SSIM = 1.000000",
                    fill=OK_FG,
                    font=font,
                )
            else:
                diff = ImageChops.difference(nat_img, ora_img)
                diff = diff.point(lambda v: min(255, v * 8))
                canvas.paste(diff, (dx, py))
                draw.text((dx + 8, py + 8), "ABS DIFF x8", fill=WARN_FG, font=font)
        y += panel_row_h

    out_png.parent.mkdir(parents=True, exist_ok=True)
    canvas.save(out_png)


def run_cmd(cmd: list[str], timeout_s: int, log_path: Path) -> tuple[int, float]:
    env = os.environ.copy()
    env["SDL_AUDIODRIVER"] = "dummy"
    t0 = time.monotonic()
    with log_path.open("w", encoding="utf-8", errors="replace") as lf:
        proc = subprocess.run(cmd, env=env, stdout=lf, stderr=subprocess.STDOUT, timeout=timeout_s)
    return proc.returncode, time.monotonic() - t0


def run_sweep(manifest_path: Path, out_dir: Path, timeout_s: int) -> int:
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    game = manifest.get("game", "N64 Game")
    exe = manifest["exe"]
    oracle_cmd_tpl: list[str] = manifest.get("oracle_cmd", [])
    scenes: list[dict[str, Any]] = manifest.get("scenes", [])
    if not scenes:
        print("ERROR: manifest contains 0 scenes (full level sweep requires >= 1 scene).", file=sys.stderr)
        return 2

    out_dir.mkdir(parents=True, exist_ok=True)
    results: list[dict[str, Any]] = []
    passed = failed = blocked = 0

    for sc in scenes:
        sid = sc["id"]
        sdir = out_dir / sid
        sdir.mkdir(parents=True, exist_ok=True)
        entry: dict[str, Any] = {
            "id": sid,
            "name": sc.get("name", sid),
            "raw_width": sc.get("raw_width", 640),
            "raw_height": sc.get("raw_height", 240),
        }
        if sc.get("blocked_reason"):
            entry["status"] = "BLOCKED"
            entry["reason"] = sc["blocked_reason"]
            blocked += 1
            results.append(entry)
            continue

        qa_path = sdir / f"{sid}.qa"
        replay_json = sdir / f"{sid}.replay.json"
        state_dir = sdir / "state"
        copied_fixture: Path | None = None
        fixture_spec = sc["save_fixture"] if "save_fixture" in sc else manifest.get("save_fixture")
        if fixture_spec:
            fixture_src = Path(str(fixture_spec))
            if not fixture_src.is_absolute():
                fixture_src = manifest_path.parent / fixture_src
            if not fixture_src.is_file():
                entry["status"] = "FAIL"
                entry["reason"] = f"save_fixture not found: {fixture_spec}"
                failed += 1
                results.append(entry)
                continue
            state_dir.mkdir(parents=True, exist_ok=True)
            copied_fixture = state_dir / fixture_src.name
            shutil.copy2(fixture_src, copied_fixture)
            entry["save_fixture"] = fixture_src.name

        warp_val = str(sc.get("warp", ""))
        if warp_val:
            entry["warp"] = warp_val

        cmd = [exe] + [
            a.replace("{out_dir}", str(sdir))
            .replace("{qa}", str(qa_path))
            .replace("{state_dir}", str(state_dir))
            .replace("{save_fixture}", str(copied_fixture) if copied_fixture else "")
            .replace("{warp}", warp_val)
            for a in sc.get("args", [])
        ]
        try:
            rc, wall = run_cmd(cmd, int(sc.get("timeout_s", timeout_s)), sdir / "run.log")
            entry["exit_code"] = rc
            entry["wall_s"] = round(wall, 2)
        except subprocess.TimeoutExpired:
            entry["status"] = "FAIL"
            entry["reason"] = f"timeout after {sc.get('timeout_s', timeout_s)}s"
            failed += 1
            results.append(entry)
            continue

        if rc != 0:
            entry["status"] = "FAIL"
            entry["reason"] = f"non-zero exit {rc}"
            failed += 1
            results.append(entry)
            continue

        if oracle_cmd_tpl and qa_path.exists():
            ocmd = [
                a.replace("{qa}", str(qa_path))
                .replace("{replay_json}", str(replay_json))
                .replace("{out_dir}", str(sdir))
                for a in oracle_cmd_tpl
            ]
            orc, _ = run_cmd(ocmd, timeout_s, sdir / "oracle.log")
            entry["oracle_exit"] = orc
            if orc == 0 and replay_json.exists():
                rep = json.loads(replay_json.read_text(encoding="utf-8"))
                entry["parity"] = rep.get("parity", False)
                entry["rgb_mae"] = rep.get("rgb_mae", 0.0)
                entry["ssim"] = rep.get("ssim", 1.0)
                entry["rdp_packets"] = rep.get("rdp_packets")
                entry["pixel_identical"] = bool(rep.get("parity")) and float(rep.get("rgb_mae", 0.0)) == 0.0

        nat_f = Path(sc["native_frame"].replace("{out_dir}", str(sdir))) if sc.get("native_frame") else sdir / "native-001.rgba"
        ora_f = Path(sc["oracle_frame"].replace("{out_dir}", str(sdir))) if sc.get("oracle_frame") else sdir / "oracle-001.rgba"
        if nat_f.exists():
            entry["native_frame"] = str(nat_f)
            entry["native_sha256"] = sha256_file(nat_f)
        if ora_f.exists():
            entry["oracle_frame"] = str(ora_f)
            entry["oracle_sha256"] = sha256_file(ora_f)
            if "native_sha256" in entry:
                entry["pixel_identical"] = entry["native_sha256"] == entry["oracle_sha256"]
                entry.setdefault("rgb_mae", 0.0 if entry["pixel_identical"] else None)
                entry.setdefault("ssim", 1.0 if entry["pixel_identical"] else None)

        ok = entry.get("parity", True) and (not oracle_cmd_tpl or entry.get("oracle_exit") == 0)
        entry["status"] = "PASS" if ok else "FAIL"
        if ok:
            passed += 1
        else:
            failed += 1
        results.append(entry)

    complete = (failed == 0 and blocked == 0 and passed == len(scenes))
    summary = {
        "schema": "n64llr.level_sweep.v1",
        "game": game,
        "complete": complete,
        "counts": {"total": len(scenes), "pass": passed, "fail": failed, "blocked": blocked},
        "scenes": results,
    }
    (out_dir / "summary.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")

    if Image is not None:
        render_collage(results, out_dir / "collage.png", f"{game} - Full Level Sweep ({passed}/{len(scenes)} PASS)")

    lines = [
        f"# {game} - Full Level Sweep Report",
        "",
        f"- **Verdict:** `{'COMPLETE (PASS)' if complete else 'INCOMPLETE'}` ({passed} pass, {failed} fail, {blocked} blocked of {len(scenes)} scenes)",
        f"- **Collage:** `collage.png` (PASS/FAIL panels displayed at 4:3 `640x480`; BLOCKED rows as compact banners)",
        "",
        "| Scene | Status | Wall s | RDP Packets | RGB MAE | SSIM | Notes |",
        "|---|---|---:|---:|---:|---:|---|",
    ]
    for r in results:
        lines.append(
            f"| `{r['id']}` ({r['name']}) | {r['status']} | {r.get('wall_s', '-')} | "
            f"{r.get('rdp_packets', '-')} | {r.get('rgb_mae', '-')} | {r.get('ssim', '-')} | {r.get('reason', '')} |"
        )
    (out_dir / "REPORT.md").write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"Sweep finished: {passed}/{len(scenes)} PASS, {failed} FAIL, {blocked} BLOCKED -> {out_dir}")
    return 0 if complete else 1


def self_test(out_dir: Path) -> int:
    if Image is None:
        print("Pillow not installed; skipping self-test.", file=sys.stderr)
        return 1
    out_dir.mkdir(parents=True, exist_ok=True)
    raw = Image.new("RGBA", (640, 240), (32, 96, 160, 255))
    nat = out_dir / "test_native.rgba"
    ora = out_dir / "test_oracle.rgba"
    nat.write_bytes(raw.tobytes())
    ora.write_bytes(raw.tobytes())
    rows = [{
        "id": "sample-scene-01",
        "name": "Sample 640x240 VI Capture",
        "status": "PASS",
        "rgb_mae": 0.0,
        "ssim": 1.0,
        "rdp_packets": 1234,
        "pixel_identical": True,
        "native_frame": str(nat),
        "oracle_frame": str(ora),
        "raw_width": 640,
        "raw_height": 240,
    }]
    out_png = out_dir / "self_test_collage.png"
    render_collage(rows, out_png, "Self-Test - 4:3 Collage Verification")
    img = Image.open(out_png)
    print(f"Self-test OK: {out_png} size={img.size[0]}x{img.size[1]}")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Mandatory full-level sweep runner & 4:3 collage builder for n64llr.")
    ap.add_argument("--manifest", type=Path, help="Path to scenes manifest JSON")
    ap.add_argument("--out", type=Path, default=Path("sweep_out"), help="Output directory")
    ap.add_argument("--timeout", type=int, default=300, help="Per-scene timeout in seconds")
    ap.add_argument("--self-test", action="store_true", help="Verify 4:3 collage rendering on a synthetic 640x240 VI frame")
    args = ap.parse_args()
    if args.self_test:
        return self_test(args.out)
    if not args.manifest:
        ap.error("--manifest is required unless --self-test is set")
    return run_sweep(args.manifest, args.out, args.timeout)


if __name__ == "__main__":
    raise SystemExit(main())
