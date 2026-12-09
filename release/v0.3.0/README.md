# EUM v0.3.0 — Windows binaries (x64)

Built from `main` (after PR #4) with `./scripts/build-windows-cross.sh`
(zig → `x86_64-windows-gnu`, `-O2 -static`).

| File | Size | What |
|---|---|---|
| `eum_ui.exe` | ~1.4 MB | Native Win32 GUI — now with **Apps / APK** (drag & drop install) |
| `eum.exe` | ~1.3 MB | CLI: doctor / plan / keymap / abi / bench / lat / **apk** |
| `eum_tests.exe` | ~1.4 MB | **284** self-checks — run it yourself |
| `SHA256SUMS` | — | `certutil -hashfile eum_ui.exe SHA256` |

## What is new in 0.3.0

* **APK install from the UI**: drag an `.apk` onto the window (or pick a file) and
  it is installed into the running guest through adb. Failure codes from
  `pm install` are translated (`INSTALL_FAILED_NO_MATCHING_ABIS` = ARM-only APK,
  rejected by design per decision C).
* `eum apk install|list|connect` in the CLI, including `--dry-run` and `--json`.
* QEMU launch line fixed for the EUM fork: `-chardev eum-input` (the chardev
  owns the pipe; `virtio-multitouch-pci` has no `chardev` property) and
  `-qmp tcp:127.0.0.1:<port>,server,nowait` (`pipe:` is not a QMP transport).
  Every instance gets its own QMP port, adb port and input pipe.
* `qemu-patch/0001` + `0002` (eum-input chardev, WASAPI audio) verified to apply
  to QEMU v8.2.0 — CI job `qemu fork patches` keeps them honest.

## Requirements

Windows 10 (2004+) or Windows 11, x64. No installer, no VC++ redistributable,
no DLLs beside the exes (static CRT; imports only OS DLLs).

## Verify before running

```powershell
Get-FileHash .\eum_ui.exe -Algorithm SHA256    # compare with SHA256SUMS
.\eum_tests.exe                                # expect: 284 checks, 0 failures
.\eum.exe apk install .\game.apk --dry-run     # prints the adb commands, runs nothing
```

## What still needs external pieces

| Piece | Why it is not here | How to get it |
|---|---|---|
| `qemu\qemu-system-x86_64.exe` | ~40–60 MB + GPL source offer | `./scripts/build-qemu-fork.sh` on Windows/MSYS2 (`docs/11`) |
| Android 11 x86_64 image (`system.qcow2`) | needs an AOSP build machine | `android/fetch_aosp.sh` on Linux (`docs/03`) |
| `platform-tools\adb.exe` | Apache-2.0, ~10 MB, optional component | put it next to `eum_ui.exe`, or set `EUM_ADB` |

APK install needs the VM running **and** an image with `service.adb.tcp.port=5555`
(already set in `android/device/eum/props.mk`). Details: `docs/13-apk-install.md`.
