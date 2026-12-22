# PUKEY GODDESS SHOT TRICK — Legacy CPU Compatibility Patch

An unofficial compatibility patch for **PUKEY GODDESS SHOT TRICK** (*Drunken Goddess Reflux*, Steam AppID `4150720`, Unreal Engine 5.8, D3D11).
It allows the game to start and run on older x86-64 CPUs that lack **SSE4.2 / POPCNT / AVX** (Intel Core 2 / Penryn era and earlier).

The patch is implemented as a drop-in proxy `version.dll`. No game files are modified.

## Status

Tested and working on:

| Component | Tested machine | Game minimum |
|---|---|---|
| CPU | Intel Core 2 Quad Q9400 (Penryn, SSE4.1 only, **no SSE4.2/POPCNT/AVX**) | Core i5-9400 |
| RAM | 4 GB | 8 GB |
| GPU | AMD Radeon R7 250X 2 GB | GeForce GTX 1050 Ti 4 GB |
| OS | Windows 10 IoT Enterprise LTSC 19044 x64 | Windows 10/11 x64 |
| Game build | 1.0.2.3104 (UE 5.8.4, D3D11 RHI) | — |

Result: the game launches through Steam, renders at ~60 FPS at 1280x720, and is playable.

> Hardware below the official minimum is still below the minimum — performance on such machines is expected to be modest.

## What was wrong

On a CPU without SSE4.2 the game failed in several stages, each hidden by the previous one:

1. **Illegal instruction at startup (silent exit, Steam exit code 777003).**
   The executable contains **274 `POPCNT` instructions** compiled in unconditionally. On a CPU without SSE4.2 they raise `STATUS_ILLEGAL_INSTRUCTION` (`0xC000001D`). The first crash happens in the SMBIOS parsing routine (`RVA 0x1323FF8`), and the built-in crash handler hits the same instruction, so `CrashReporterCrashed` (777003) is returned with no error dialog.
2. **Missing `D3D12Core.dll`.**
   The game exports `D3D12SDKPath=".\D3D12\x64\"` and `D3D12SDKVersion=618`, but the Steam depot only contains empty `Binaries\Win64\D3D12\x64` folders — no `D3D12Core.dll`. Loading fails with `D3D error 887e0003: Unable to load D3D12Core.dll`.
3. **Explicit SSE4.2 capability check.**
   A startup routine (`RVA 0x1325980`) checks a CPU feature bitmask; without SSE4.2 it shows *"This CPU does not support a required feature (SSE4.2)."* and sets `GIsRequestingExit`, so the engine quietly exits with code 1 after compiling shaders.
4. **SIMD library aborts on CPU dispatch level < 2.**
   An audio/DSP SIMD library (libsamplerate-style) contains 42 identical CPUID detector functions. On this CPU the detector returns level 1 (SSE4.1 only), while every dispatch stub calls `abort()` for levels below 2. This crashed the audio mixer thread first, then the game thread during map loading (`Abort signal received`).
5. **Severe slowdown of a hot bit-counting routine.**
   A map-loading helper (`RVA 0x3E75B80`) uses four `POPCNT` instructions inside a loop and is called millions of times. Replacing `POPCNT` with generic software trampolines made it tens of times slower and stalled loading on a black screen; it needed a dedicated SSSE3 implementation.

On AMD GPUs there is also a separate, game-side rendering bug (glitched/pink character animations), fixed by using DXVK (see [Optional: AMD rendering artifacts](#optional-amd-rendering-artifacts)).

## What the patch does

`version.dll` is placed next to `PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe`. The game imports `VERSION.dll`, so Windows loads the proxy from the application directory.

On `DLL_PROCESS_ATTACH` it verifies the executable's bytes and patches process memory in place:

- **All 274 `POPCNT` instructions** are replaced with `JMP` to generated trampolines. Each trampoline:
  - saves `rax/rcx/rdx`,
  - loads the source operand,
  - calls a small assembly helper (`pc_swar_asm`) that computes the population count using SWAR arithmetic,
  - restores registers and writes the result to the destination register,
  - executes any instruction overlapped by the 5-byte `JMP` (relocated into the trampoline),
  - jumps back to the original code stream.
- **SSE4.2 check bypass** at `RVA 0x1325C27`: `jne` → `jmp` (`75 68` → `EB 68`), skipping the "CPU not supported" exit path.
- **42 SIMD detector functions** (407-byte CPUID routines) are patched to return dispatch level 2 (`mov eax, 2; ret`). Level 2 kernels use at most SSE4.1/SSSE3/SSE3 instructions supported by Core 2.
- **Hot function `RVA 0x3E75B80`** is replaced at its entry with an SSSE3 (`pshufb` + `psadbw`) bit-count implementation from `src/fastkernels.c`.
- The proxy exports **all 17 `version.dll` functions** (`GetFileVersionInfo*`, `VerQueryValue*`, `VerFindFile*`, `VerInstallFile*`, `VerLanguageName*`, `GetFileVersionInfoByHandle`) and forwards them to `C:\Windows\System32\version.dll`. Exporting all of them is required because `steamclient64.dll` also imports `VERSION.dll` and needs the ANSI entry points during `SteamAPI_Init`.

All patch sites are signature-checked (`orig` bytes) before patching. If the game executable does not match the supported build, the DLL does nothing and the game is left untouched. Patch status is logged to `%TEMP%\pkey_proxy.log`.

## Installation

### 1. Patch DLL (required)

Download `version.dll` from [Releases](../../releases) and copy it to:

```
SteamLibrary\steamapps\common\PUKEY_GODDESS_SHOT_TRICK\PUKEY_GODDESS_SHOT_TRICK\Binaries\Win64\
```

(That is the folder containing `PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe`.)

Launch the game from Steam as usual.

### 2. D3D12Core.dll (required if the game reports error 887e0003)

The Steam depot is missing `D3D12Core.dll`, which the executable expects in `Binaries\Win64\D3D12\x64\` (Agility SDK version 1.618).

Download **Microsoft.Direct3D.D3D12** version **1.618.5** from NuGet: <https://www.nuget.org/packages/Microsoft.Direct3D.D3D12/1.618.5>

Extract the `.nupkg` (it is a ZIP archive) and copy:

```
build/native/bin/x64/D3D12Core.dll       -> Binaries\Win64\D3D12\x64\D3D12Core.dll
build/native/bin/x64/d3d12SDKLayers.dll  -> Binaries\Win64\D3D12\x64\d3d12SDKLayers.dll  (optional, debug layer only)
```

`D3D12Core.dll` is used by the engine for GPU capability detection; rendering itself uses D3D11.

### Optional: AMD rendering artifacts

On some AMD GPUs (Radeon HD 7000 / R7 250X / R9 270X and similar) the game has a known rendering bug: new scenes show only dark silhouettes / purple distorted outlines until the next animation plays. This is a game-side issue with native D3D11 on those GPUs, not caused by this patch.

Workaround (confirmed working on R7 250X and R9 270X): install **DXVK 1.10.3** and copy its x64 `d3d11.dll` and `dxgi.dll` next to the game executable (`Binaries\Win64\`). The game then renders through Vulkan (D3D11 → Vulkan translation).

Download: <https://github.com/doitsujin/dxvk/releases/tag/v1.10.3>

Vulkan is supported by the AMD legacy driver on GCN 1.0 GPUs (Vulkan 1.2 on R7 250X with driver 27.20.15030.4000). Performance is usually similar; occasional micro-stutters happen while DXVK compiles new pipelines and become rarer as its shader cache fills up. Delete `d3d11.dll` and `dxgi.dll` to roll back to native D3D11.

### Optional: `steam_appid.txt`

Only needed if you want to launch the shipping executable directly (outside Steam). Create `steam_appid.txt` containing `4150720` in `Binaries\Win64\`. Not required for normal Steam launches.

## Uninstall / rollback

Delete `version.dll` from `Binaries\Win64\` (and optionally `D3D12\x64\D3D12Core.dll`, `D3D12\x64\d3d12SDKLayers.dll`, `d3d11.dll`, `dxgi.dll`, `steam_appid.txt` if you added them). The original game files are never modified.

Steam's "Verify integrity of game files" may remove or ignore added files; simply copy them again if needed.

## Building from source

Requirements:

- Python 3.10+ (tested with Python 3.14)
- Zig compiler available as Python package: `python -m pip install ziglang` (tested with ziglang 0.17.1)

```powershell
powershell -ExecutionPolicy Bypass -File build.ps1
```

This produces `dist\version.dll` using:

```
python -m ziglang cc -target x86_64-windows-gnu -shared -O2 ^
  -o dist\version.dll ^
  src\version_proxy.c src\fastkernels.c src\pc_swar.S src\version.def
```

Note: do **not** pass a global `-mssse3` flag when building — `fastkernels.c` enables SSSE3 per function with `__attribute__((target("ssse3")))` so that zig's cached CRT libraries do not have to be rebuilt.

To regenerate the trampoline table for a different executable build:

```
python -m pip install pefile capstone
python tools\gen_tramp.py "<path-to>\PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe" src
```

(only useful if the fixed RVAs/byte patterns are updated for the new build; the current patch matches game build 1.0.2.3104).

## Repository layout

```
build.ps1                  Build script (zig cc via python -m ziglang)
src/
  version_proxy.c          Proxy DLL entry point, patcher, all 17 version.dll exports
  version.def              Export list for version.dll
  detectors.h              Generated 42 SIMD detector patches (level 2)
  fastkernels.c            SSSE3 replacement for hot bit-count routine RVA 0x3E75B80
  pc_swar.S                SWAR popcount helper (rax -> rax, clobbers rcx/rdx)
  tramp_blob.bin           Machine code of 274 trampolines
  tramp_table.h            Trampoline metadata {rva, cover, blob_off, ...}
tools/
  gen_tramp.py             Generator for the POPCNT trampoline blob/table (pefile + capstone)
docs/
  TECHNICAL.md             Detailed technical notes, offsets and patch list
LICENSE                    MIT
```

## Technical notes

See [docs/TECHNICAL.md](docs/TECHNICAL.md) for the full breakdown of RVAs, patch bytes, trampoline layout, debugging methodology and verification.

## Credits and legal notes

- Patch code: MIT License (see `LICENSE`).
- **DXVK** by doitsujin / DXVK contributors (zlib license), not bundled — see the official release link above.
- **Direct3D 12 Agility SDK** redistributable (`D3D12Core.dll`, `d3d12SDKLayers.dll`) © Microsoft, not bundled — download from NuGet.
- Game *PUKEY GODDESS SHOT TRICK* / *Drunken Goddess Reflux* © WHO YOU / Alliance Arts. This project is unofficial, is not affiliated with or endorsed by the developers or publisher, and contains no game files.
- Use at your own risk. The patch only affects a local single-player game executable in memory; it does not bypass any DRM or online protection.
