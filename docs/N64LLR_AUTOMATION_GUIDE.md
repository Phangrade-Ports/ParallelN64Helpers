# Running the n64llr Automation & Parity Pipeline

This guide explains how to point yourself—or your AI coding agent—at the silent headless automation and bit-exact RDP parity pipeline for [`RetroPortingToolKit/n64llr`](https://github.com/RetroPortingToolKit/n64llr).

## 1. Repositories

| Repository | Purpose |
|---|---|
| [`Phangrade-Ports/ParallelN64Helpers`](https://github.com/Phangrade-Ports/ParallelN64Helpers) | Max-accuracy headless N64 reference runner (Angrylion + ParaLLEl-RDP, PNG + WAV export). |
| [`RetroPortingToolKit/n64llr`](https://github.com/RetroPortingToolKit/n64llr) | N64 low-level recompiler and runtime. |

### Required `n64llr` PRs (until merged to `main`)

Merge or check out in order:
1. **PR `#314`** — Diagnostics (`h_ring_query`), silent `--headless` automation, OSD gate, segmented cadence metrics.
2. **PR `#315`** — Vulkan timing/prewarm, fenced async HDR staging, HLE optimization & native GCC PGO.
3. **PR `#316`** — VI-bounded `QASNAP01` graphics replay export (`n64llr.qa_snapshot.v1`) and strict `paraLLEl-RDP` parity reader.

## 2. Quickstart (Manual)

1. **Build `ParallelN64Helpers`:**
   ```powershell
   git clone https://github.com/Phangrade-Ports/ParallelN64Helpers.git
   cd ParallelN64Helpers
   .\build.cmd
   ```
   Place `parallel_n64_libretro.dll` (Windows x64) in `cores\parallel_n64_libretro.dll` (or pass `--core PATH`).

2. **Build `n64llr` (with PRs `#314`–`#316`)** with your own legally obtained ROM (never commit ROMs or RAM dumps):
   - Use the measurement build enabled by PR `#316` to capture VI-bounded `QASNAP01` graphics snapshots during silent headless runs (`--headless`, muted/dummy audio).
   - Run the strict `paraLLEl-RDP` parity reader from PR `#316` against the exported `.qasnap` files to compare color, depth, coverage, and native VI output (targeting **SSIM 1.000000 / RGB MAE 0.0000**).
   - Run `parallel_headless.exe` with default max-accuracy settings (`angrylion-sync=High`, `dma-timing=registers`, `cpucore=pure_interpreter`) for cold-boot reference PNG + WAV captures when checking timing, camera, or audio parity.

## 3. Copy-Paste Prompt for Your AI Agent

Paste the block below directly into your coding agent (fill in your local ROM path and target game):

```text
Set up and run the silent headless automation + RDP parity pipeline for n64llr on <GAME_NAME>:

1. Clone https://github.com/Phangrade-Ports/ParallelN64Helpers and build it with build.cmd
   (using parallel_n64_libretro.dll in cores/ or --core). Keep its max-accuracy defaults
   (angrylion-sync=High, dma-timing=registers, cpucore=pure_interpreter).
2. Use https://github.com/RetroPortingToolKit/n64llr with PRs #314, #315, and #316 applied
   (in that order) if not yet merged into main.
3. Run all tests 100% silently and headlessly (--headless, dummy audio driver, zero visible
   windows, zero speaker output) using my local ROM at <PATH_TO_ROM.z64>. Never copy ROMs,
   RAM dumps, or personal paths into any git repo.
4. MANDATORY FULL LEVEL SWEEP (do NOT stop after opening gameplay arrival — a run that only checks opening arrival is INCOMPLETE! Enumerate every level/area/dungeon/course via stage-select, entrance/warp table, or save fixtures, and explicitly mark any unreached area as BLOCKED with reason; not just opening gameplay arrival — include towns,
   dungeons/courses, bosses, menus, and gameplay states via saves/warps where possible). For
   each scene:
   - Measure paced FPS, frame-time p50/p99, unpaced VI/s, display-list ms/VI, and audio
     (nonzero mix, 0 underruns, 0 lost frames, 0 clipping).
   - Export VI-bounded QASNAP01 graphics snapshots and run PR #316's strict paraLLEl-RDP
     parity check (report SSIM, RGB MAE, and packet counts).
   - Where needed, run ParallelN64Helpers for cold-boot Angrylion reference PNG + WAV checks.
5. Output a concise REPORT.md, machine-readable summary.json, and a visually inspected
   side-by-side diff collage PNG of all tested scenes:
   - Keep raw 640x240 VI buffers untouched for byte-exact parity hashing, but resize every
     panel in the human-readable collage PNG to proper 4:3 aspect ratio (e.g., 640x480) so
     frames are not vertically squished/stretched.
   - Use plain ASCII ('x', '-') or explicit UTF-8 encoding in Pillow collage labels so
     Windows cp1252 never renders mojibake.
```
