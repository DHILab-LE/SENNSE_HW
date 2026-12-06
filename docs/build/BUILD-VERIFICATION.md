# SENNSE build verification

This document summarizes how the SENNSE firmware builds were verified and what the verification does not cover. The full verification was done for 0.0.2, before distribution; 0.1.0 was checked with a reduced procedure (next section). The procedure for reproducing the environment is in [BUILD.md](BUILD.md); the detailed records are in [dependency-manifest.json](dependency-manifest.json).

## 0.1.0 build check (6 December 2026)

| Item | Value |
|---|---|
| Firmware | SENNSE 0.1.0 (record v2, merged into `main`, not released) |
| PlatformIO environment | `esp32_wroom` |
| Host | macOS arm64 (Darwin 24.6.0), Python 3.11.7, PlatformIO Core 6.2.0 |

What was done:

1. **Build from the repository.** `pio run -e esp32_wroom` after `-t clean`. The platform and tool packages were those already installed in the PlatformIO core, at the versions frozen in `platformio.ini`, the same listed in the 0.0.2 package table below; they were **not** downloaded again into an empty core and **not** compared with independent archives.
2. **Committed files only.** A second build from a `git archive` copy of `main`, with libraries freshly downloaded into the copy, gave the same RAM and flash usage, the same dependency graph and no warnings. Its `firmware.bin` differs, as expected (next sections).
3. **Compiler warnings.** None.
4. **Firmware identity.** `SENNSE`, `0.1.0`.
5. **Linked archive members.** Taken from the linker map. Compared with 0.0.2: the ESP32Ping library is no longer linked (the code stopped using it; it is still in the dependency graph), and some C and C++ runtime members were added.
6. **SPIFFS image.** Generated with `buildfs`; `data/config.json` is the committed template. The image is 131,072 bytes because the SPIFFS partition is 128 KB since 0.0.3 (`partitions_sennse.csv`).

| Output | Result |
|---|---|
| RAM (static) | 65,848 bytes |
| Flash (application) | 1,348,429 bytes |
| `firmware.bin` size | 1,356,272 bytes |
| `spiffs.bin` size | 131,072 bytes |

Hashes and the source file list are in `dependency-manifest.json`, which now describes this build; `platformio.ini` and `partitions_sennse.csv` are listed among the source inputs. The firmware was also flashed on one node and run for several cycles, outside this build check (see CHANGELOG.md).

## 0.0.2 verification (November 2026)

The rest of this document records the 0.0.2 verification. Its reference results were replaced in the manifest by those of 0.1.0.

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

- **Other host platforms.** The full verification was done only on Windows AMD64. 0.1.0 was built on macOS arm64 with the reduced check above. Linux was not validated.
- **Offline builds.** Building requires network access to the PlatformIO registry, GitHub and PyPI. The availability of these sources in the future cannot be guaranteed by this verification.
- **Hardware.** The verification is limited to building. No board was flashed as part of it, and it does not include any runtime, sensor, radio, network or OTA testing.
- **License compliance.** License texts and evidence were collected, but compliance of the distribution has not been verified. The applicable Bosch BSEC2 terms, the complete collection of SDK notices, and the obligations arising from LGPL and EPL components remain open.
