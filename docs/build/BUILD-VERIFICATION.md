# SENNSE build verification

This document summarizes how the SENNSE firmware builds were verified and what the verification does not cover. The full verification was done for 0.0.2 on Windows and repeated for 0.1.1 on macOS (next section), with the package comparison described there. The procedure for reproducing the environment is in [BUILD.md](BUILD.md); the detailed records are in [dependency-manifest.json](dependency-manifest.json).

## 0.1.1 verification (10 December 2026)

| Item | Value |
|---|---|
| Firmware | SENNSE 0.1.1 (commit `a736f9c`) |
| PlatformIO environment | `esp32_wroom` |
| Host | macOS arm64 (Darwin 24.6.0), Python 3.11.7, PlatformIO Core 6.2.0 |

What was verified:

1. **Clean build.** A new Python 3.11.7 virtual environment, with the packages of `requirements-build.txt`, and a new, empty PlatformIO core directory, following [BUILD.md](BUILD.md) with the macOS equivalents of its commands. Every platform package, tool and library was freshly downloaded; no earlier build output, object cache or package cache was used.
2. **Committed files only.** The project was a `git archive` copy of the release commit, without the developer's internal directories.
3. **Dependency selection.** `pio pkg list` and the dependency graph of the build match the frozen versions in [BUILD.md](BUILD.md), including the three Git commits. The linker map lists the same 903 archive members as 0.1.0.
4. **Package integrity.** The PlatformIO registry does not serve its package archives outside the PlatformIO client, so the archives could not be downloaded independently as for 0.0.2. Instead every file of the six platform and tool packages was compared with a copy installed independently, weeks earlier, in another PlatformIO core on the same host:

   | Package | Version | Files compared | Result |
   |---|---|---:|---|
   | espressif32 | 7.1.3 | 474 | identical |
   | framework-arduinoespressif32 | 4.20017.260907+sha.dcc1105b | 10,058 | identical |
   | toolchain-xtensa-esp32 (darwin_arm64) | 8.4.0+2021r2-patch5 | 1,865 | identical |
   | tool-esptoolpy | 2.41100.260830 | 199 | identical (see below) |
   | tool-mkspiffs | 2.230.0 | 4 | identical |
   | tool-scons | 4.41101.0 | 221 | identical |

   tool-esptoolpy also contains `_contrib`, the host Python packages that its post-install step adds. The new core has exactly the versions of `requirements-esptool-constraints.txt`; the older copy, installed without the constraints, had bitarray 3.12.4 and pycparser 3.12. These are host tools and are not compiled into the firmware.
5. **Python environment.** The installed packages match `requirements-build.txt`. On macOS pip also installs chardet 5.2.0, a PlatformIO Core dependency on hosts other than Windows; it is recorded in the manifest.
6. **Compiler warnings.** None.
7. **Reproducibility.** After `-t clean`, a second build in the same directory produced a bit-for-bit identical `firmware.bin`.
8. **SPIFFS image.** Generated with `buildfs`; identical to the 0.1.0 image (SHA-256 in the manifest).

| Output | Result |
|---|---|
| RAM (static) | 65,848 bytes |
| Flash (application) | 1,350,481 bytes |
| `firmware.bin` size | 1,358,320 bytes |
| `spiffs.bin` size | 131,072 bytes |

**Image size and directory.** The firmware embeds the absolute paths of 22 framework source files, used in assertion messages. A build from another PlatformIO core or project directory therefore differs in those bytes and in size. The 0.1.1 image distributed by OTA was built from the same commit in a shorter directory: 1,356,320 bytes, SHA-256 `0658f46f340b8c64ade9d0f3888feecc774663f8e7bbca934262195007edf0de`; its package-path strings are 2,002 bytes shorter, which accounts for the whole size difference.

**Not covered.** Windows was not repeated for 0.1.1. License compliance (in particular the Bosch BSEC2 terms) is still open, as for 0.0.2. Hardware behavior is not part of the build verification; the release was run on four nodes (see CHANGELOG.md).

0.1.0 (6 December 2026, not released) had a reduced check: a build with the packages already installed and a second build from a `git archive` copy, without the empty core and the package comparison.

## 0.0.2 verification (November 2026)

The rest of this document records the 0.0.2 verification. Its reference results were replaced in the manifest by those of 0.1.1.

## Scope

| Item | Value |
|---|---|
| Firmware | SENNSE 0.0.2 |
| PlatformIO environment | `esp32_wroom` |
| Host | Windows AMD64, Python 3.11.7, PlatformIO Core 6.2.0 |
| Date | November 2026 |

## What was verified

1. **Clean build.** The firmware was built in a new Python virtual environment with a new, empty PlatformIO core directory. All packages were freshly downloaded, and no earlier build output, object cache or package cache was used.
2. **Self-contained source set.** The build was repeated from a source copy without the developer's internal test sources, and it succeeded with identical RAM and flash usage. The `platformio.ini` delivered with the distribution defines only `esp32_wroom`. Its effective configuration was compared with the verified one, option by option (with PlatformIO's configuration output, not by a new build), and was identical.
3. **Package integrity.** Before compiling, every file of the six platform and tool packages was compared with an independently downloaded copy of the corresponding archive. All files matched:

   | Package | Version | Files compared |
   |---|---|---:|
   | espressif32 | 7.1.3 | 474 |
   | framework-arduinoespressif32 | 4.20017.260907+sha.dcc1105b | 10,058 |
   | toolchain-xtensa-esp32 | 8.4.0+2021r2-patch5 | 1,455 |
   | tool-esptoolpy | 2.41100.260830 | 199 |
   | tool-mkspiffs | 2.230.0 | 4 |
   | tool-scons | 4.41101.0 | 221 |

4. **Dependency selection.** The versions and the three Git commits listed in [BUILD.md](BUILD.md) were confirmed from the dependency graph, the compiler dependency files (the headers actually included) and the linker map (the archives actually linked). Registry packages with the same names as the Git dependencies were downloaded as transitive dependencies, but the build used the approved Git sources.
5. **Compiler warnings.** None were recorded.
6. **Firmware identity.** The firmware title and version embedded in the image are `SENNSE` and `0.0.2`.
7. **SPIFFS image.** The image was generated, then unpacked, and its `config.json` was byte-for-byte identical to `data/config.json`.

## Reference results

| Output | Result |
|---|---|
| RAM (static) | 62,860 bytes |
| Flash (application) | 1,161,345 bytes |
| `firmware.bin` size | 1,168,064 bytes |
| `spiffs.bin` size | 1,441,792 bytes |

The SHA-256 values of these outputs are recorded in `dependency-manifest.json` (`reference_build`, `spiffs_image`) to identify the reference build.

## Verified buildability is not bit-for-bit reproducibility

What was verified is **buildability**: the frozen sources and packages produce a working build, with the same dependency selection, the same memory usage and no warnings. **Bit-for-bit reproducibility was not verified and is not claimed.**

Two builds of the same sources in different directories were compared:

- RAM and flash usage were identical.
- The dependency graphs and the linked archive members were identical.
- All ELF sections loaded into the device memory were identical.
- The `firmware.bin` files differed in 65 bytes, all in the embedded ELF SHA-256, the image checksum and the final image digest.
- Non-loaded ELF debug information, which contains build paths, also differed.

A build made in another directory or on another computer should therefore be compared on these properties, not on its file hash. Different paths, tools, build dates or generated data can change the output files without changing the firmware's behavior.

## Not covered

- **Other host platforms.** The full verification was done on Windows AMD64 (0.0.2) and on macOS arm64 (0.1.1). Linux was not validated.
- **Offline builds.** Building requires network access to the PlatformIO registry, GitHub and PyPI. The availability of these sources in the future cannot be guaranteed by this verification.
- **Hardware.** The verification is limited to building. No board was flashed as part of it, and it does not include any runtime, sensor, radio, network or OTA testing.
- **License compliance.** License texts and evidence were collected, but compliance of the distribution has not been verified. The applicable Bosch BSEC2 terms, the complete collection of SDK notices, and the obligations arising from LGPL and EPL components remain open.
