# Third-party licenses and distribution obligations

EUM's own code is Apache-2.0 (see `LICENSE`). The shipped product bundles the
components below. **Nothing in the installer may be shipped until every row is
checked off.**

| Component | Version (target) | License | Obligation in our distribution | Status |
|---|---|---|---|---|
| QEMU (Android-emulator fork) + our patches | 8.x fork | **GPL-2.0-or-later** | Ship complete corresponding source (`dist-source/eum-qemu-src-<ver>.tar.xz`), our patches included, plus a written 3-year offer. No additional restrictions on the source. | ⬜ must be staged by `package.ps1` |
| gfxstream | AOSP 11 | Apache-2.0 | Preserve NOTICE + state modifications | ⬜ |
| ANGLE | latest | BSD-3-Clause | Reproduce copyright notice + disclaimer | ⬜ |
| virglrenderer (fallback path) | 0.10+ | MIT | Reproduce notice | ⬜ |
| AOSP system image | 11.0.0_r48 | Apache-2.0 (+ BSD in places) | NOTICE file per partition; source offer | ⬜ |
| Qt 6 (Quick/Gui/Core) | 6.5 LTS | **LGPL-3.0** (or commercial) | Dynamic linking only; allow the user to replace Qt DLLs; publish our Qt modifications (none planned) | ⬜ |
| NSIS | 3.09 | zlib/libpng | Notice in installer's about screen | ⬜ |
| Microsoft VC++ runtime | 14.3x | Microsoft redistributable terms | Redistributable package only, unmodified | ⬜ |
| **libndk_translation** | — | **Proprietary (Google)** | **Not redistributable.** Must NOT be inside our installer or image unless licensed. | 🚫 **blocker** |
| Intel Houdini | — | Proprietary, EOL | Not licensable | 🚫 |
| Google Mobile Services | — | Proprietary | Never bundled; user installs their own APK | 🚫 |
| PUBG Mobile assets / Tencent marks | — | Trademark | No use in product name/logo; descriptive "supports" wording with disclaimer only | ⚠️ review |

## GPL-2.0 compliance checklist (QEMU)

1. [ ] `git archive` of the exact fork revision used to build `qemu-system-x86_64.exe`
2. [ ] Our patches applied and included (`qemu-patch/*.patch`)
3. [ ] Build scripts + toolchain versions needed to reproduce the binary
4. [ ] `SOURCE/` directory inside the installer **or** a written offer valid 3 years
5. [ ] `About` screen links to the source location
6. [ ] No licence text contradicts GPL (no "all rights reserved" on the binary)

## LGPL-3.0 compliance checklist (Qt)

1. [ ] Qt linked dynamically (no `-static`, no `qt_internal_add_static`)
2. [ ] Qt DLLs shipped unmodified (if patched, ship the patched source)
3. [ ] `LICENSE.LGPLv3` + Qt's `NOTICE` present next to the DLLs
4. [ ] Users can substitute their own Qt build (no signature/loader lock-in)

## Trademark note

The product must not be named after the game. Documentation may state
"supports running PUBG Mobile" with the disclaimer that Tencent does not
endorse or support this emulator.

## Before release

`scripts/package.ps1` refuses to build a "signed" installer when the GPL source
tarball is missing — see the guard in step 2 of that script.
