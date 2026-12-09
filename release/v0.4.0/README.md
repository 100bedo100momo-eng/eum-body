# EUM v0.4.0 — Windows binaries (x64)

Built from branch `arena/1831e7f1-eum-body` with `./scripts/build-windows-cross.sh`
(zig → `x86_64-windows-gnu`, `-O2 -static`).

| File | Size | What |
|---|---|---|
| `eum_ui.exe` | ~1.4 MB | Native Win32 GUI — **Quick Boot** (save on exit / measured resume) + **split APK install** with a real progress bar |
| `eum.exe` | ~1.4 MB | CLI: doctor / plan / keymap / abi / bench / lat / apk / **quickboot** |
| `eum_tests.exe` | ~1.5 MB | **416** self-checks — run it yourself |
| `SHA256SUMS` | — | `certutil -hashfile eum_ui.exe SHA256` |

## What is new in 0.4.0

**Quick Boot over QMP** (`core/src/quickboot.cpp`, `quickboot_qmp.cpp`, `docs/14`)

* Stopping the VM runs `stop → savevm quickboot → cont` on QMP. The snapshot is
  written only if `savevm` really succeeded, and the VM always resumes — a
  frozen guest is never left behind.
* Starting runs `info snapshots → stop → loadvm quickboot → cont` and **measures
  the resume time**, comparing it with the 10 s budget. The UI shows the measured
  number (`resumed in 3200 ms`, or an explicit "over budget" message).
* Sessions shorter than 30 s never produce a snapshot (`TooShort`): restoring a
  half-booted guest is worse than a cold boot.
* A changed config hash invalidates the snapshot (cold boot once, re-saved on the
  next clean exit).
* Restore is done over QMP instead of `-loadvm` on the command line, so a stale
  snapshot can never stop the VM from booting.
* New CLI: `eum quickboot save|status|drop --port N [--tag T] [--json]`.

**Split APKs + real progress** (`core/src/adb.cpp`, `core/src/apk_install`-style
orchestrator `adb::install_split`, `docs/13`)

* `base.apk` + `split_config.*.apk` install in one `pm` session
  (`install-create → install-write × N → install-commit`).
* ARM splits (`arm64_v8a`, `armeabi-v7a`) are classified and **refused before
  anything is pushed** (decision C), and listed as skipped in both UI and CLI.
* The progress bar is driven by bytes actually written to `adb exec-in`'s stdin
  (`exec-in`, not `shell`: the Windows shell mangles binary stdin). No timers.
* `eum apk install <files...> | --dir <folder> | --dry-run | --json`; the UI
  file picker is multi-select and drag & drop installs the whole dropped set.

## Requirements

Windows 10 (2004+) or Windows 11, x64. No installer, no VC++ redistributable,
no DLLs beside the exes (static CRT; imports only OS DLLs).

## Verify before running

```powershell
Get-FileHash .\eum_ui.exe -Algorithm SHA256    # compare with SHA256SUMS
.\eum_tests.exe                                # expect: 416 checks, 0 failures
.\eum.exe apk install .\base.apk .\split_config.x86_64.apk --dry-run
```

## What still needs external pieces

| Piece | Why it is not here | How to get it |
|---|---|---|
| `qemu\qemu-system-x86_64.exe` | ~40–60 MB + GPL source offer | `./scripts/build-qemu-fork.sh` on Windows/MSYS2 (`docs/11`) |
| Android 11 x86_64 image (`system.qcow2`) | needs an AOSP build machine | `android/fetch_aosp.sh` on Linux (`docs/03`) |
| `platform-tools\adb.exe` | Apache-2.0, ~10 MB, optional component | put it next to `eum_ui.exe`, or set `EUM_ADB` |
| gfxstream GPU-state snapshots | not in upstream QEMU 8.2 | emulator fork (`docs/11`, limits in `docs/14`) |

Quick Boot and APK install need the VM running, and the image must expose adb
over TCP (`service.adb.tcp.port=5555`, already set in
`android/device/eum/props.mk`). Details: `docs/13-apk-install.md`,
`docs/14-quick-boot.md`.
