# ParallelN64Helpers

Headless Nintendo 64 reference captures for port QA using the [ParaLLEl-N64](https://github.com/libretro/parallel-n64) libretro core. The runner replays one controller from cold boot and exports selected frames as PNG and stereo audio as PCM WAV.

> **Using this with `n64llr`?** See [docs/N64LLR_AUTOMATION_GUIDE.md](docs/N64LLR_AUTOMATION_GUIDE.md) for repo links, quickstart steps, and a copy-paste prompt for AI agents.

## Build and run

Run `build.cmd` on Windows x64 with the Visual Studio 2022 C++ tools. Place the [64-bit core](https://buildbot.libretro.com/nightly/windows/x86_64/latest/parallel_n64_libretro.dll.zip) in `cores\parallel_n64_libretro.dll` beside the executable, or pass `--core PATH`. Supply your own cartridge dump.

```powershell
.\build.cmd
.\parallel_headless.exe --rom game.z64 --frames 2160 --inputs start.txt --shot-frames "1800,2160" --out-dir captures --wav captures\audio.wav
```

Frame numbers start at 1. Each input row gives `frame stickX stickY [buttons...]` and replaces the previous state until the next row. The sample presses Start on frames 1801 through 1820. Omit `--inputs` for neutral input.

## Accuracy settings

The default uses single-threaded Angrylion and the ParaLLEl RSP. Maximum accuracy sets `angrylion-sync=High`, `dma-timing=registers` and `cpucore=pure_interpreter`. Use `--gfx parallel` for synchronous Vulkan rendering.

Repeat `--set parallel-n64-<option>=<value>` to override individual settings, for example `--set parallel-n64-dma-timing=fixed`. Timing changes can alter the captured scene. Compare runs with the same core revision and options.

The bundled [libretro and Vulkan headers](https://github.com/libretro/parallel-n64/tree/df52ac47ba39cc9708ce493cd046950d8a51c886) match the tested ParaLLEl N64 1.0 core at `df52ac4`. The core, game data and captures stay local.
