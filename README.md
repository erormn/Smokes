<a id="readme-top"></a>

<div align="center">

[![License: BSD-3-Clause][license-shield]][license-url]
[![C++20][cpp-shield]][cpp-url]
[![Platform: Windows x64][platform-shield]][platform-url]

<br />
<a href="https://github.com/erormn/Smokes">
  <img src="docs/images/smoke-icon.svg" alt="Smokes HUD Icon" width="88" height="88">
</a>

<h3 align="center">Smokes</h3>

<p align="center">
  Bayesian Optimization smoke lineup finder for Counter-Strike 2 (offline <code>-insecure</code> practice only).
  <br />
  <br />
  <a href="#getting-started">Getting Started</a>
  &middot;
  <a href="#usage">Usage</a>
  &middot;
  <a href="#s2mg-map-geometry">S2MG Format</a>
</p>
</div>

<details>
  <summary>Table of Contents</summary>
  <ol>
    <li><a href="#about">About</a></li>
    <li><a href="#built-with">Built With</a></li>
    <li><a href="#getting-started">Getting Started</a></li>
    <li><a href="#usage">Usage</a></li>
    <li><a href="#s2mg-map-geometry">S2MG Map Geometry</a></li>
    <li><a href="#license">License</a></li>
  </ol>
</details>

## About

Smokes finds CS2 smoke lineups from your standing spot to any target in tens of milliseconds.

Instead of throwing grenades in real time, the DLL traces trajectories in memory through CS2's `CGameTraceManager::TraceShape` (or offline `.s2mg` BVH geometry). A Matérn-3/2 Gaussian Process with Expected Improvement searches static throw modes (`Stand` and `Jump` with `LMB`, `LMB+RMB`, and `RMB`), polishes the best candidate with coordinate refinement, and checks four `±0.2°` angle offsets for stability.

Physics constants are fitted offline against real CS2 Dust2 lineups using extracted Rubikon collision meshes from `world_physics.vmdl_c`. Both `Smokes.dll` and `SmokesInjector.exe` check for `-insecure` on `cs2.exe` and refuse to load without it.

<p align="right">(<a href="#readme-top">back to top</a>)</p>

## Built With

- C++20 (MSVC `/W4 /WX /arch:AVX2`)
- [Eigen 3.4](https://eigen.tuxfamily.org/) (optional Intel MKL via `-DSMOKES_USE_MKL=ON`)
- [MinHook](https://github.com/TsudaKageyu/minhook)
- [Catch2 v3](https://github.com/catchorg/Catch2)
- Python 3, `zstandard`, and `numpy` for the `.vpk` to `.s2mg` exporter

<p align="right">(<a href="#readme-top">back to top</a>)</p>

## Getting Started

You need Windows 10/11 x64, Visual Studio 2022, CMake 3.25+, and CS2 launched with `-insecure` on an offline server (`sv_cheats 1`).

```powershell
cmake --preset x64-debug
cmake --build --preset x64-debug
ctest --preset x64-debug --output-on-failure
```

<p align="right">(<a href="#readme-top">back to top</a>)</p>

## Usage

1. Start CS2 with `-insecure` and load a map (`map de_dust2`).
2. Inject the DLL:
   ```powershell
   .\build\x64-debug\Debug\SmokesInjector.exe .\build\x64-debug\Debug\Smokes.dll
   ```
3. Run commands in game chat:
   - `!target here` sets the smoke destination to your position.
   - `!find [tolerance]` searches static lineups from where you stand (default `25u`, stops early on hit or stall).
   - `!demo` teleports and aims you at the best lineup (`setpos_exact` and `setang`) so you can throw and verify it.
   - `!status` and `!stop` check or stop the controller.
   - Press `END` to unload `Smokes.dll`.

<p align="right">(<a href="#readme-top">back to top</a>)</p>

## S2MG Map Geometry

The `S2MG` v1 format stores stripped Rubikon collision geometry and a prebuilt 32-byte-node BVH so tests and physics calibration run offline without CS2.

```powershell
python tools\MapExporter\ExportMap.py "<cs2>\game\csgo\maps\de_dust2.vpk" maps\de_dust2.s2mg
```

The exporter reads `world_physics.vmdl_c`, keeps solid `m_meshes` and triangulated `m_hulls`, and drops `playerclip`, `npcclip`, `sky`, `trigger`, `ladder`, and `water`.

```c
typedef struct {
    uint32_t magic;        /* 0x474D3253 ("S2MG") */
    uint32_t version;      /* 1 */
    uint32_t vertex_count;
    uint32_t index_count;  /* 3 * tri_count */
    uint32_t node_count;
    uint32_t reserved[3];
} s2mg_header_t;           /* 32 B */
```

<p align="right">(<a href="#readme-top">back to top</a>)</p>

## License

BSD 3-Clause License. See [`LICENSE`](LICENSE).

<p align="right">(<a href="#readme-top">back to top</a>)</p>

[license-shield]: https://img.shields.io/badge/License-BSD_3--Clause-blue.svg?style=for-the-badge
[license-url]: https://github.com/erormn/Smokes/blob/main/LICENSE
[cpp-shield]: https://img.shields.io/badge/C%2B%2B-20-00599C?style=for-the-badge&logo=cplusplus&logoColor=white
[cpp-url]: https://en.cppreference.com/w/cpp/20
[platform-shield]: https://img.shields.io/badge/Platform-Windows_x64-0078D6?style=for-the-badge
[platform-url]: https://github.com/erormn/Smokes
