# EUM v0.2.0 — Windows binaries (x64)

Built from tag `v0.2.0` (merge commit of PR #1) with
`./scripts/build-windows-cross.sh` (zig → `x86_64-windows-gnu`, `-O2 -static`).

| File | Size | What |
|---|---|---|
| `eum_ui.exe` | ~1.3 MB | Native Win32 GUI (PE32+, subsystem=GUI) |
| `eum.exe` | ~1.2 MB | CLI: doctor / plan / keymap / abi / bench / lat |
| `eum_tests.exe` | ~1.3 MB | 156 self-checks — run it yourself |
| `SHA256SUMS` | — | `certutil -hashfile eum_ui.exe SHA256` |

## Requirements
Windows 10 (2004+) or Windows 11, x64. No installer, no VC++ redistributable,
no DLLs beside the exes (static CRT; imports only OS DLLs: kernel32, user32,
gdi32, shell32, ole32, advapi32, powrprof + the UCRT that ships with Windows).

## Verify before running
```powershell
Get-FileHash .\eum_ui.exe -Algorithm SHA256   # compare with SHA256SUMS
.\eum_tests.exe                               # expect: 156 checks, 0 failures
```

## What it can do without extra downloads
Diagnostics (BIOS/WHPX/GPU/power/disk), presets, key-mapping editor with drag &
drop, sensitivity per optic, profile import/export/validation, macro policy,
QEMU command-line planning, ABI gate, input-path benchmark.

## What still needs external pieces
- `qemu\qemu-system-x86_64.exe` — build from `qemu-patch/` (not shipped: ~120 MB
  and it must be built from the Android-emulator fork for gfxstream + Quick Boot).
- An **x86_64** Android system image (see `android/fetch_aosp.sh`).

The UI states this explicitly instead of failing silently.

## Provenance
These are convenience builds committed because the release-asset upload API is
not reachable from the environment that produced them. The canonical artifacts
are the `eum-windows-x64` upload from the `build-windows` workflow (Actions →
artifacts). Both are built from the same sources; checksums above are for these
files.
