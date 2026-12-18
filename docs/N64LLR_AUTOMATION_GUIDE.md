# N64 (`n64llr`) Automated Testing & Parity Pipeline Guide

This guide explains how to point an AI coding agent (or run locally) at our silent headless automation, full-level sweep, and `paraLLEl-RDP` visual/audio parity pipeline for `n64llr` native N64 ports.

---

## 1. Repositories You Need

| Repository | Purpose |
|---|---|
| **[Phangrade-Ports/ParallelN64Helpers](https://github.com/Phangrade-Ports/ParallelN64Helpers)** | Standalone headless `libretro` runner (`parallel_headless.exe`) using **paraLLEl-N64** at max accuracy (`angrylion-sync=High`, `dma-timing=registers`, `cpucore=pure_interpreter`) + reusable `scripts/n64_level_sweep.py` runner & `4:3` collage builder. |
| **[RetroPortingToolKit/n64llr](https://github.com/RetroPortingToolKit/n64llr)** | Core N64 static recompiler & runtime. Ensure PRs **`#314`**, **`#315`**, and **`#316`** are merged or checked out in order (headless drive, `QASNAP01` VI-bounded capture, and strict `paraLLEl-RDP` parity replay oracle). |

---

## 2. Everything the Automation Pipeline Can Do

1. **100% Silent Headless Execution:** Runs with zero visible windows and zero speaker output (`--headless`, `SDL_AUDIODRIVER=dummy`), safe for unattended overnight or CI sweeps.
2. **Strict `QASNAP01` Graphics Parity (PR `#316`):** Captures VI-bounded RDP command streams and replays them through an independent `paraLLEl-RDP` oracle — checking color, depth, coverage, and VI output (`SSIM 1.000000`, `RGB MAE 0.0000`, `0` differing fields).
3. **Independent Cold-Boot Reference (`ParallelN64Helpers`):** Captures independent Angrylion PNG + WAV output from a clean emulator boot to cross-check CPU/RSP/HLE/audio/timing behavior before the RDP.
4. **Mandatory Full-Level Sweep (`scripts/n64_level_sweep.py`):** Drives a manifest of every level, town, dungeon, course, and boss (via stage-select, entrance/warp table, or save fixtures) and flags the run `INCOMPLETE` if any scene is skipped or fails.
5. **Paced & Unpaced Performance + Audio Telemetry:** Measures 60 Hz paced FPS, frame-time p50/p99, unpaced VI/s headroom, display-list ms/VI, and audio integrity (nonzero mix, 0 clipping, 0 underruns, 0 HLE task mismatches).
6. **Human-Readable `4:3` Diff Collages:** Preserves raw `640x240` N64 VI buffers for byte-exact SHA-256 parity while rendering every `PASS`/`FAIL` panel in `collage.png` at proper **`4:3` (`640x480`)** and every `BLOCKED` scene as a compact single-line banner with ASCII-safe labels (no Windows `cp1252` mojibake).

---

## 3. Recommended Order for a "Full Automation" Pass

Run these stages **in order** so you fail fast on toolchain issues before spending hours on captures:

1. **Stage 0 - Toolchain & Measurement Build:**
   - **Windows note:** If the game's recomp/companion build requires Linux MIPS GCC (e.g., `zeldaret` OOT/MM), install **WSL2 Ubuntu** (`wsl --install -d Ubuntu`) and `gcc-mips-linux-gnu` rather than substituting Zig/Clang (which can cause linker/size bugs).
   - Build `ParallelN64Helpers` (`.\build.cmd`, place `parallel_n64_libretro.dll` in `cores\`).
   - Build the target `n64llr` game with PRs `#314`, `#315`, `#316` included.
2. **Stage 1 - Cold-Boot Smoke & Independent Reference:**
   - Verify clean silent headless boot to Title/Menu + input responsiveness into opening gameplay.
   - Capture cold-boot Angrylion PNG + WAV references with `parallel_headless.exe`.
3. **Stage 2 - Mandatory Full Level Sweep (`scripts/n64_level_sweep.py`):**
   - Build a `levels.json` manifest enumerating **every** level/area/dungeon/course/boss (using stage-select, warp/entrance hooks, or save fixtures).
   - Run `python scripts/n64_level_sweep.py --manifest levels.json --out sweep_out` to capture `QASNAP01` + run strict `paraLLEl-RDP` parity on every scene.
   - Do **not** stop at opening gameplay arrival; any unreachable area must be explicitly marked `BLOCKED` with its exact reason.

### Unblocking Full Level Sweeps (When a Game Starts at 0% Save)

A fresh `0%` save can usually only reach the opening room or tutorial hub (for example, a DK64 run starting from an empty save reaches `7 PASS / 26 BLOCKED`). In that case, `summary.json` honestly sets `"complete": false` and exits non-zero — **that is an honest gate failure, not a parity pass.** Never drop unreachable levels from `levels.json` just to turn the sweep green.

To unblock every canonical level, world, dungeon, boss, and arena in one sweep, use one of these three sanctioned methods (in priority order):

1. **Add a QA `--warp <map>[,<exit>]` / `--stage-select` CLI flag** to the recomp target using the game's pinned decomp symbols (for example, in DK64: `DestMap` / `DestExit` / `initiateTransition` or the game's built-in map transition hook). Gate the flag strictly to headless/QA mode or the explicit CLI option so normal player behavior is completely unchanged.
2. **Use validated save-state (`--load-state`) or save-file (`save_fixture`) fixtures** in `levels.json`. When a scene specifies `"save_fixture"` (a pre-populated `.eep`, `.sra`, `.fla`, or `.sav` file; relative paths resolve next to `levels.json`), `n64_level_sweep.py` copies it into `{out_dir}/state` before launching the target executable. Top-level `"save_fixture"` acts as a default that per-scene entries may override or set to `null`.
3. **Use scripted progression routes (`--input-script`)** for short games, menus, or linear opening sequences that can be reached reliably within a small frame budget.

#### Example `levels.json` using `--warp` and `save_fixture`

`n64_level_sweep.py` substitutes `{out_dir}`, `{qa}`, `{state_dir}`, `{save_fixture}`, and `{warp}` in each scene's `"args"` list so `--warp`, `--load-state`, and save directories work uniformly across any `n64llr` game:

```json
{
  "game": "Example N64 Title",
  "exe": "build/game_recomp.exe",
  "save_fixture": "fixtures/all_worlds_unlocked.eep",
  "oracle_cmd": [
    "python", "tools/qa_replay.py",
    "--input", "{qa}",
    "--report", "{replay_json}",
    "--frame-out", "{out_dir}/oracle-001.rgba"
  ],
  "scenes": [
    {
      "id": "hub-overworld",
      "name": "Main Hub Overworld",
      "warp": "34,0",
      "args": [
        "--headless",
        "--save-dir", "{state_dir}",
        "--warp", "{warp}",
        "--qa-snap", "{qa}",
        "--frame-out", "{out_dir}/native-001.rgba"
      ]
    },
    {
      "id": "world-01-boss",
      "name": "World 1 Boss Arena",
      "save_fixture": "fixtures/world1_boss.eep",
      "args": [
        "--headless",
        "--save-dir", "{state_dir}",
        "--load-state", "fixtures/world1_boss.savestate",
        "--qa-snap", "{qa}",
        "--frame-out", "{out_dir}/native-001.rgba"
      ]
    },
    {
      "id": "final-arena",
      "name": "Final Boss Arena",
      "blocked_reason": "Requires --warp map ID hook or cleared-save fixture"
    }
  ]
}
```

In `collage.png`, every `PASS` and `FAIL` scene renders at full **`4:3` (`640x480`)** per panel (`NATIVE | ORACLE | DIFF`), while any remaining `BLOCKED` scene renders as a compact 1-line amber-bordered banner (`[BLOCKED] <id> - <name> | <reason>`) so tall sweeps stay fast to open and easy to read.

4. **Stage 3 - Performance & Audio Gate:**
   - Run paced (60 Hz) and unpaced headless timing passes on representative heavy scenes; record p50/p99 frame time, VI/s, and audio PCM stats (nonzero, 0 clip, 0 HLE mismatches, underrun check where audio stream is active).
5. **Stage 4 - Visual Inspection & Sign-Off:**
   - Open `sweep_out/collage.png` (`4:3` `640x480` panels) and inspect every row by eye before declaring PASS.
   - Deliver `REPORT.md`, `summary.json`, and `collage.png` (never commit ROMs, RAM dumps, or local user paths).

---

## 4. Quickstart (`scripts/n64_level_sweep.py`)

```powershell
# 1. Verify Pillow & 4:3 collage output on a synthetic 640x240 VI frame:
python scripts/n64_level_sweep.py --self-test --out test_collage

# 2. Run a full-level sweep from your game's manifest:
python scripts/n64_level_sweep.py --manifest levels.json --out sweep_out --timeout 300
```

---

## 5. Copy-Paste Prompt for Your AI Agent

Paste the block below directly into your coding agent (fill in your local ROM path and target game):

```text
Run a complete "Full Automation" QA & parity pass for n64llr on <GAME_NAME> in the exact
stage order from https://github.com/Phangrade-Ports/ParallelN64Helpers/blob/main/docs/N64LLR_AUTOMATION_GUIDE.md:

Stage 0 - Setup:
- Clone https://github.com/Phangrade-Ports/ParallelN64Helpers and build it with build.cmd
  (keep max-accuracy defaults: angrylion-sync=High, dma-timing=registers, cpucore=pure_interpreter).
- Use https://github.com/RetroPortingToolKit/n64llr with PRs #314, #315, and #316 applied.
- On Windows, use WSL2 / real MIPS GCC if required by the game build (avoid ad-hoc Clang/LLD
  workarounds unless unavoidable). Never commit ROMs, RAM dumps, or personal paths.

Stage 1 - Cold-Boot Smoke & Reference:
- Run 100% silently and headlessly (--headless, SDL_AUDIODRIVER=dummy, zero visible windows,
  zero speaker output) using my local ROM at <PATH_TO_ROM.z64>.
- Confirm input-responsive arrival into gameplay and capture ParallelN64Helpers Angrylion
  reference PNG + WAV files.

Stage 2 - MANDATORY FULL LEVEL SWEEP (do NOT stop after opening gameplay arrival):
- Stopping after opening arrival is INCOMPLETE. Enumerate every level/area/dungeon/course/boss
  via stage-select, entrance/warp table, or save fixtures into a levels.json manifest.
- Run ParallelN64Helpers/scripts/n64_level_sweep.py --manifest levels.json --out sweep_out
  so every scene captures QASNAP01, passes PR #316's strict paraLLEl-RDP parity check
  (SSIM 1.000000, RGB MAE 0.0000), and renders at proper 4:3 (640x480) with ASCII-safe labels.
- Explicitly mark any unreached area as BLOCKED with its exact reason.

Stage 3 - Performance & Audio Gate:
- Measure paced 60 Hz FPS, frame-time p50/p99, unpaced VI/s, display-list ms/VI, and audio
  (nonzero PCM, 0 clipping, 0 HLE task mismatches; report underruns honestly or null if unmeasured).

Stage 4 - Visual Inspection & Deliverables:
- Visually inspect sweep_out/collage.png by eye (confirming proper 4:3 aspect ratio and clean text)
  and deliver REPORT.md, summary.json, and collage.png.
```
