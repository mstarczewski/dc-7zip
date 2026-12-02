# dc-7zip

[![Build Status](https://github.com/mstarczewski/dc-7zip/actions/workflows/ci.yml/badge.svg)](https://github.com/mstarczewski/dc-7zip/actions/workflows/ci.yml)
[![Latest Release](https://img.shields.io/github/v/release/mstarczewski/dc-7zip?include_prereleases&label=Release)](https://github.com/mstarczewski/dc-7zip/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/mstarczewski/dc-7zip/total?label=Downloads)](https://github.com/mstarczewski/dc-7zip/releases)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

[![Linux](https://img.shields.io/badge/Linux-CachyOS%20%2F%20Arch%20(Qt6)-success?logo=linux&logoColor=white)](#installation-in-double-commander)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white)](#building-from-source)
[![7-Zip](https://img.shields.io/badge/7--Zip-system%207z.so-blue)](#requirements)
[![Qt 6](https://img.shields.io/badge/Qt-6-41CD52?logo=qt&logoColor=white)](#requirements)

Fast, native **WCX (Packer)** plugin for **Double Commander (Qt6)** on Linux, built in pure C++20 directly against the system 7-Zip COM library (`/usr/lib/7zip/7z.so`) — zero external wrapper libraries, full support for encrypted archives, and all 60+ formats handled by 7-Zip.

---

## Why dc-7zip?

On Linux (Qt6 Double Commander), existing 7-Zip archive handling has painful real-world issues:

- **Encrypted file preview hangs:** Previewing (`F3` / external viewer) encrypted files such as **PDFs** inside password-protected archives can freeze Double Commander with the built-in `sevenzip.wcx` plugin.
- **Archivers (CLI) limitations:** Falling back to Double Commander's CLI *Archivers* (`7z` / `7z (ro)`) breaks seamless `F5` copying into already-open encrypted archives and lacks clean in-memory password management.

`dc-7zip` replaces both with a clean, crash-safe native C++20 WCX implementation directly on top of the system `7z.so`.

---

## Features

- **Smooth preview (`F3`) & extraction of encrypted files (including PDFs):**
  - Thread-safe native Qt6 password dialog (properly marshaled from background worker threads to the Qt6 UI thread — never freezes Double Commander).
  - **Show password** toggle and **Remember password (for TTL)** checkbox; passwords live strictly in RAM with secure zeroing and are never written to disk.
- **Full read / write / update / delete inside encrypted archives:**
  - Open an encrypted `.7z` (with or without `-mhe` header encryption, solid or non-solid) or encrypted `.zip` (AES-256 / ZipCrypto) in one panel, press `F5` to copy/overwrite files or `F8` to delete files/directories — newly added entries are automatically encrypted with the archive's password and `-mhe` header encryption is preserved.
- **Fast $O(N)$ extraction of solid `.7z` archives:**
  - Single-file previews (`F3`) extract directly with zero overhead; multi-file extractions and archive tests lazily batch each solid block (`kpidBlock`) in a single pass.
- **All 60+ formats supported by system `7z.so`:**
  - **Read & Write:** `7z`, `zip`, `tar`, `wim`, `gz`/`gzip`, `bz2`/`bzip2`, `xz`, `b64`
  - **Read & Extract:** `rar`/`rar5`, `zst`/`tzst`, `iso`, `udf`, `cab`, `chm`, `deb`, `rpm`, `ar`, `arj`, `cpio`, `dmg`, `ext2`/`ext3`/`ext4`, `fat`, `ntfs`, `apfs`, `hfs`, `squashfs`, `vhd`, `vhdx`, `vdi`, `vmdk`, `qcow2`, `nsis`, `msi`/`compound`, `lzh`/`lha`, `xar`, `lzma`, `z`, multi-volume archives (`.7z.001`, `.part1.rar`, `.z01`), and content-detected (`Ctrl+PgDn`) SFX / renamed archives.
- **Crash-safe atomic updates & path security:**
  - Archive modifications write to a private (`0600`, `O_EXCL`) sibling temp file and atomically `rename()` only after `7z.so` succeeds; cancelling mid-operation leaves the original archive untouched.
  - Archive paths are sanitized against `..` directory traversal (Zip-Slip), and symlink following is protected against circular directory loops.
- **Rich Qt6 Configuration Dialog (`ConfigurePacker`):**
  - **Compression tab:** 5 one-click presets (*Balanced*, *Fast backup*, *Maximum compression*, *Fast updates / non-solid*, *Encrypted vault — Store*), compression level, 7z/ZIP methods, dictionary size (`-md`), word size (`-mfb`), solid block size (`-ms`), CPU threads, and a **live RAM estimator** for packing & unpacking.
  - **Packing & Filters tab:** header compression (`-mhc`), BCJ/BCJ2 executable filters (`-mf`), POSIX permissions, optional `ctime`/`atime`, symlink storage vs dereferencing, wildcard exclude patterns (e.g. `.git;*.tmp;node_modules`), and custom 7z parameters (with safe fallback preserving `-mhe`).
  - **Encryption & Library tab:** `-mhe=on`, ZIP AES-256 / ZipCrypto, password cache TTL + instant RAM wipe button, `7z.so` path + live **Reload**, and a searchable **Supported formats…** viewer with one-click clipboard copy of recommended WCX extensions.

---

## Requirements

Primary target: **CachyOS / Arch Linux** with **Double Commander (Qt6)** (`x86_64-Linux-qt6`). Other Linux distributions work by building from source.

### CachyOS / Arch Linux / EndeavourOS / Manjaro
```bash
sudo pacman -S --needed base-devel cmake ninja 7zip qt6-base
```

> `qt6-base` is optional (used for the native Qt6 configuration & password dialogs; pass `-DENABLE_QT6_DIALOG=OFF` to build with zero GUI toolkit dependencies, falling back to Double Commander's Extension API dialogs).

---

## Building from Source

```bash
git clone https://github.com/mstarczewski/dc-7zip.git
cd dc-7zip
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure -V
```

The compiled plugin is created at `build/dc7zip.wcx`.

Optional install to user directory (`~/.local/lib/doublecmd/wcx/dc7zip.wcx`):
```bash
cmake --install build
```

---

## Installation in Double Commander

1. Open **Configuration → Options → Archivers** and **disable** (`Enabled = off`) the CLI profiles `7z` and `7z (ro)` so Double Commander does not fall back to external CLI tools.
2. Open **Configuration → Options → Plugins → Plugins WCX (Archivers)**.
3. Click **Add** and select `build/dc7zip.wcx` (or `~/.local/lib/doublecmd/wcx/dc7zip.wcx`).
4. Click **Configure** on `dc7zip.wcx` → **Encryption & Library → Supported formats… → Copy recommended WCX extensions**, and assign those extensions (at minimum `7z`) to `dc7zip.wcx`.
5. Disable or move `dc7zip.wcx` **above** the built-in `sevenzip.wcx` for overlapping extensions so only one WCX plugin handles `.7z`.
6. Restart Double Commander if replacing an already-loaded plugin binary.

---

## Testing Standalone

The automated WCX test host exercises `dc7zip.wcx` directly via `dlopen` and cross-verifies generated archives with `/usr/bin/7z` (plain & encrypted `-mhe=on` / data-only 7z, `F5` updates, overwrites, `F8` deletes, AES-256 ZIP, TAR, XZ, GZ, WIM, ZSTD, multi-volume `.7z.001`, 200-file solid batch extraction, abort rollback, security fallbacks, excludes, and circular symlinks):

```bash
ctest --test-dir build --output-on-failure -V
```

---

## License

Licensed under the [MIT License](LICENSE).
