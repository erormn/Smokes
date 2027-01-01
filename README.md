<a id="readme-top"></a>

<div align="center">

[![License: BSD-3-Clause][license-shield]][license-url]
[![C++20][cpp-shield]][cpp-url]
[![Platform: Windows x64][platform-shield]][platform-url]

<br />
<a href="https://github.com/erorndev/Smokes">
  <img src="docs/images/smoke-icon.svg" alt="Smokes HUD Icon" width="88" height="88">
</a>

<h3 align="center">Smokes</h3>

<p align="center">
  Bayesian Optimization smoke lineup generator for Counter-Strike 2 (offline <code>-insecure</code> practice only).
  <br />
  <br />
  <a href="#getting-started">Getting Started</a>
  &middot;
  <a href="#usage">Usage</a>
  &middot;
  <a href="#s2mg-map-geometry-container">S2MG Format</a>
</p>
</div>

<details>
  <summary>Table of Contents</summary>
  <ol>
    <li><a href="#about-the-project">About The Project</a></li>
    <li><a href="#built-with">Built With</a></li>
    <li><a href="#getting-started">Getting Started</a></li>
    <li><a href="#usage">Usage</a></li>
    <li><a href="#s2mg-map-geometry-container">S2MG Map Geometry Container</a></li>
    <li><a href="#license">License</a></li>
  </ol>
</details>

## About The Project

**Smokes** finds reproducible Counter-Strike 2 smoke lineups from your current standing position to any target location in tens of milliseconds.

- **Instant in-memory simulation**: Traces directly against CS2's `CGameTraceManager::TraceShape` (or offline `.s2mg` BVH geometry) without throwing grenades in real time.
- **Bayesian Optimization**: Uses a Matérn-3/2 Gaussian Process with Expected Improvement, Halton warm-starts, and UCB1 mode selection across clean static throw modes (`Stand` / `Jump` with `LMB`, `LMB+RMB`, `RMB`), followed by coordinate refinement and a 4-point `±0.2°` stability check.
- **Calibrated Source 2 physics**: Fitted offline against real CS2 Dust2 lineups using extracted Rubikon collision meshes (`world_physics.vmdl_c`).
- **Strict `-insecure` safety gate**: Both `Smokes.dll` and `SmokesInjector.exe` refuse to load unless `cs2.exe` was launched with `-insecure`.

<p align="right">(<a href="#readme-top">back to top</a>)</p>

## Built With

- C++20 (MSVC `/W4 /WX /arch:AVX2`)
- [Eigen 3.4](https://eigen.tuxfamily.org/) (optional Intel MKL backend via `-DSMOKES_USE_MKL=ON`)
- [MinHook](https://github.com/TsudaKageyu/minhook)
- [Catch2 v3](https://github.com/catchorg/Catch2)
- Python 3 + `zstandard` + `numpy` (offline `.vpk -> .s2mg` exporter)

<p align="right">(<a href="#readme-top">back to top</a>)</p>

## Getting Started

### Prerequisites

- Windows 10/11 x64 with Visual Studio 2022 (MSVC) and CMake 3.25+
- Counter-Strike 2 launched with **`-insecure`** on an offline practice server (`sv_cheats 1`)

### Build

```powershell
cmake --preset x64-debug
cmake --build --preset x64-debug
ctest --preset x64-debug --output-on-failure
```

<p align="right">(<a href="#readme-top">back to top</a>)</p>

## Usage

1. Launch CS2 with `-insecure` and load an offline map (`map de_dust2`).
2. Inject the DLL:
   ```powershell
   .\build\x64-debug\Debug\SmokesInjector.exe .\build\x64-debug\Debug\Smokes.dll
   ```
3. Use in-game chat commands:
   - `!target here` — set smoke destination to your current position.
   - `!find [tolerance]` — dynamically search static lineups from your current spot (default tolerance `25u`).
   - `!demo` — teleport and aim at the best found lineup (`setpos_exact` + `setang`); throw manually to verify.
   - `!status` / `!stop` — inspect or stop active state.
   - Press `END` — unload `Smokes.dll` cleanly.

<p align="right">(<a href="#readme-top">back to top</a>)</p>

## S2MG Map Geometry Container

`Smokes` includes a map-agnostic **Source 2 Map Geometry (`S2MG` v1)** binary format and exporter for offline physics calibration and unit testing without launching CS2.

```powershell
python tools\MapExporter\ExportMap.py "<cs2>\game\csgo\maps\de_dust2.vpk" maps\de_dust2.s2mg
```

The `.s2mg` file stores only solid Rubikon collision triangles (`m_meshes` + triangulated `m_hulls`, excluding `playerclip`, `npcclip`, `sky`, `trigger`, `ladder`, `water`) and a prebuilt 32-byte-node BVH:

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

Distributed under the BSD 3-Clause License. See [`LICENSE`](LICENSE) for details.

<p align="right">(<a href="#readme-top">back to top</a>)</p>

[license-shield]: https://img.shields.io/badge/License-BSD_3--Clause-blue.svg?style=for-the-badge
[license-url]: https://github.com/erorndev/Smokes/blob/main/LICENSE
[cpp-shield]: https://img.shields.io/badge/C%2B%2B-20-00599C?style=for-the-badge&logo=cplusplus&logoColor=white
[cpp-url]: https://en.cppreference.com/w/cpp/20
[platform-shield]: https://img.shields.io/badge/Platform-Windows_x64-0078D6?style=for-the-badge
[platform-url]: https://github.com/erorndev/Smokes
