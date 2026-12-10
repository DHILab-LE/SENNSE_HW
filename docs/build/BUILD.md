# Building SENNSE 0.0.2

This document describes how to reproduce the build environment in which the SENNSE 0.0.2 firmware (PlatformIO environment `esp32_wroom`) and its SPIFFS image were verified. The results of that verification are in [BUILD-VERIFICATION.md](BUILD-VERIFICATION.md).

For everyday development the PlatformIO IDE extension for Visual Studio Code can be used instead (see the main [README](../../README.md)). The extension installs its own PlatformIO Core, so it is not covered by the verification described here.

## Files in this directory

| File | Purpose |
|---|---|
| `BUILD.md` | This procedure |
| `BUILD-VERIFICATION.md` | What was verified, with the reference results and the limits of the verification |
| `requirements-build.txt` | Exact Python packages of the reference environment, including PlatformIO Core 6.2.0 |
| `requirements-esptool-constraints.txt` | pip constraints for the post-install step that the esptool package runs |
| `dependency-manifest.json` | Documentary record of versions, origins, Git commits, archive SHA-256 values, license evidence and reference outputs |

PlatformIO resolves dependencies only from `platformio.ini`, and pip installs only what is listed in `requirements-build.txt`. **`dependency-manifest.json` is documentation and is not read by any tool.**

## Reference host

| Item | Reference |
|---|---|
| Operating system | Windows, AMD64 (0.0.2); macOS arm64 also verified for 0.1.1 |
| Python | 3.11.7, exactly |
| PlatformIO Core | 6.2.0, installed from `requirements-build.txt` |
| Git | Must be on `PATH`: three dependencies are fetched from Git repositories. Git for Windows 2.52.0 was used. |
| Network | Required. Packages are downloaded from the PlatformIO registry, GitHub and PyPI. |

macOS arm64 was verified for 0.1.1 with the same steps (a `venv` from Python 3.11.7, the same environment variables and `pio` commands; see [BUILD-VERIFICATION.md](BUILD-VERIFICATION.md)). Linux has not been validated. The PowerShell commands below are Windows-specific.

### Short paths are required on Windows

The compiler command line grows with the length of the PlatformIO core path. With a long core path it can exceed the Windows limit of 32,767 characters, and the build then fails with a `CreateProcess` error. Use a short PlatformIO core directory, such as `C:\SENNSE-build\pio-core` in the example below, and keep the project path reasonably short as well. No compiler flag or project file needs to be changed.

## Frozen dependencies

Every version is fixed in `platformio.ini`. Do not run `pio pkg update` and do not edit the version specifications: newer packages have not been verified.

| Component | Version or commit |
|---|---|
| Platform `platformio/espressif32` | 7.1.3 |
| `framework-arduinoespressif32` (Arduino ESP32 core 2.0.17, ESP-IDF 4.4.7) | 4.20017.260907+sha.dcc1105b |
| `toolchain-xtensa-esp32` | 8.4.0+2021r2-patch5 |
| `tool-esptoolpy` (esptool 4.11.0) | 2.41100.260830 |
| `tool-mkspiffs` | 2.230.0 |
| `tool-scons` | 4.41101.0 |
| ArduinoJson | 6.21.6 |
| ArduinoHttpClient | 0.6.2 |
| ThingsBoard client SDK | 0.15.0 |
| TBPubSubClient (Git) | `b0c50f2743378363799a381f39912eac44231caf` |
| BME68x Sensor Library | 1.3.40408 |
| Bosch BSEC2 library | 1.10.2610 (BSEC algorithm 2.6.1.0) |
| AsyncTCP (Git) | `ef448a8a1dffe4ec1b72326dd5a26211ff227b49` |
| ESPAsyncWebServer (Git) | `ad3741d159f9cfd50c567e81b67f3bef1dc6d89f` |
| OneButton | 2.6.2 |
| MCCI LoRaWAN LMIC library | 4.1.1 |
| ESP32Ping | 1.7.0 |

## Procedure

The example uses `C:\SENNSE-build` as a working location, with the project copied to `C:\SENNSE-build\project`. Any short, writable location can be used. Run the commands in PowerShell.

### 1. Create a dedicated Python environment

```powershell
py -3.11 -m venv C:\SENNSE-build\venv
$py = 'C:\SENNSE-build\venv\Scripts\python.exe'
& $py --version
```

The last command must print `Python 3.11.7`: `py -3.11` alone does not guarantee the patch version.

### 2. Install PlatformIO Core and its Python dependencies

```powershell
& $py -m pip --isolated --disable-pip-version-check --no-cache-dir install --index-url https://pypi.org/simple -r C:\SENNSE-build\project\docs\build\requirements-build.txt
```

### 3. Select a new PlatformIO core directory

Set these variables in the same PowerShell session before PlatformIO installs any package:

```powershell
$env:PLATFORMIO_CORE_DIR = 'C:\SENNSE-build\pio-core'
$env:PLATFORMIO_CACHE_DIR = 'C:\SENNSE-build\pio-core\.cache'
$env:PLATFORMIO_BUILD_CACHE_DIR = $null
$env:PLATFORMIO_SETTING_ENABLE_TELEMETRY = 'no'
$env:PYTHONEXEPATH = $py
$env:PIP_INDEX_URL = 'https://pypi.org/simple'
$env:PIP_NO_CACHE_DIR = '1'
$env:PIP_DISABLE_PIP_VERSION_CHECK = '1'
$env:PIP_DEFAULT_TIMEOUT = '25'
$env:PIP_RETRIES = '0'
$env:PIP_NO_INPUT = '1'
$env:PIP_CONSTRAINT = 'C:\SENNSE-build\project\docs\build\requirements-esptool-constraints.txt'
```

When it is installed, the esptool package runs its own pip step. `PIP_CONSTRAINT` makes that step install the recorded versions. The pip settings also keep that step from using a pip cache shared with other projects. These packages are host tools; none of them is compiled into the firmware.

### 4. Install the frozen packages

```powershell
& $py -m platformio --version
& $py -m platformio pkg install --no-save -d C:\SENNSE-build\project -e esp32_wroom
```

The first command must report `PlatformIO Core, version 6.2.0`.

### 5. Check the resolved dependencies

```powershell
& $py -m platformio pkg list -d C:\SENNSE-build\project -e esp32_wroom
```

Compare the listed versions with the table above. The three Git dependencies must show the approved commits; PlatformIO prints them as a `+sha.` suffix, for example `TBPubSubClient @ 2.12.1+sha.b0c50f2`. Packages with the same names as the Git dependencies can also be downloaded from the registry as transitive dependencies. That is expected: the build must use the Git sources. Stop if a version or commit differs. Do not install a newer version to make the build pass.

### 6. Build the firmware and the SPIFFS image

```powershell
& $py -m platformio run -d C:\SENNSE-build\project -e esp32_wroom
& $py -m platformio run -d C:\SENNSE-build\project -e esp32_wroom -t buildfs
```

Outputs, in `.pio\build\esp32_wroom\` inside the project:

| File | Content |
|---|---|
| `firmware.bin` | Application image |
| `firmware.elf`, `firmware.map` | Linked image with symbols, and linker map |
| `bootloader.bin`, `partitions.bin` | Bootloader and partition table |
| `spiffs.bin` | SPIFFS image built from the `data/` directory (`config.json`) |

The reference build reports 62,860 bytes of RAM and 1,161,345 bytes of flash. See [BUILD-VERIFICATION.md](BUILD-VERIFICATION.md) for how to compare your results.

Flashing is described in the main [README](../../README.md). Uploading the SPIFFS image replaces the stored device configuration (see the README).

## Troubleshooting

| Symptom | Action |
|---|---|
| `CreateProcess` failure, or an error about a command that is too long, during compilation | Use a shorter `PLATFORMIO_CORE_DIR` and project path |
| Missing files inside an installed package, although its version is correct | Remove the PlatformIO core directory created in step 3 and repeat from step 3. Do not copy files into package directories by hand. |
| A Git dependency cannot be fetched | Check that Git is on `PATH` and that GitHub is reachable |
| A version or commit differs from the table | Do not continue. Check that `platformio.ini` is unmodified and that the core directory is a new one. |

Do not point this procedure at a PlatformIO core directory, package cache or `.pio` directory that other projects have used.

## Licensing notice

Building downloads third-party components, including the proprietary Bosch BSEC2 algorithm library (`libalgobsec.a`). Automatic download does not establish acceptance of, or compliance with, its license terms. The license review of the distribution is not complete. The third-party license texts collected so far are in the `LICENSES/` directory of the distribution and are listed in `dependency-manifest.json`.
