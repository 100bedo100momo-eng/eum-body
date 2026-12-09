#!/usr/bin/env bash
# Verify that the EUM QEMU patches apply cleanly to a pristine upstream tree.
#
# This is the check that can run anywhere (no compilers, no Windows needed):
#   1. download the exact upstream tarball the patches were written against,
#   2. `git apply --check --whitespace=error-all` each patch in order,
#   3. apply them,
#   4. re-parse the modified qapi schemas with QEMU's own parser and assert that
#      the new chardev / audiodev entries are really there.
#
# What it does NOT do: compile. See docs/11-qemu-fork-build.md for the compile
# step and the machine it needs.
#
# Usage:
#   ./scripts/verify-qemu-patches.sh [work-dir]
set -euo pipefail

QEMU_TAG="${QEMU_TAG:-v8.2.0}"
WORK="${1:-${WORK:-${TMPDIR:-/tmp}/eum-qemu-verify}}"
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
URL="https://codeload.github.com/qemu/qemu/tar.gz/refs/tags/${QEMU_TAG}"
TARBALL="$WORK/qemu-${QEMU_TAG}.tar.gz"
SRC="$WORK/src"

say() { printf '== %s\n' "$*"; }
die() { printf '[error] %s\n' "$*" >&2; exit 1; }

command -v git >/dev/null || die "git is required"
command -v python3 >/dev/null || die "python3 is required"

mkdir -p "$WORK"

if [ ! -f "$TARBALL" ]; then
    say "downloading QEMU $QEMU_TAG"
    if command -v curl >/dev/null; then
        curl -fL --retry 3 --retry-delay 2 -o "$TARBALL.part" "$URL"
    elif command -v wget >/dev/null; then
        wget -O "$TARBALL.part" "$URL"
    else
        die "need curl or wget to fetch $URL"
    fi
    mv "$TARBALL.part" "$TARBALL"
fi
say "tarball: $TARBALL ($(wc -c <"$TARBALL") bytes)"

rm -rf "$SRC"
mkdir -p "$SRC"
tar xzf "$TARBALL" -C "$SRC" --strip-components=1
[ -f "$SRC/meson.build" ] || die "unexpected tarball layout (no meson.build)"
[ -f "$SRC/chardev/meson.build" ] || die "unexpected tarball layout (no chardev)"

cd "$SRC"
# A throwaway git repo so `git apply` has an index and can check mode/whitespace.
git init -q .
git add -A -f >/dev/null
git -c user.email=ci@eum.local -c user.name=ci commit -qm "pristine $QEMU_TAG" >/dev/null

shopt -s nullglob
patches=("$ROOT"/qemu-patch/[0-9]*.patch)
[ ${#patches[@]} -gt 0 ] || die "no patches found in $ROOT/qemu-patch"

for p in "${patches[@]}"; do
    git apply --check --whitespace=error-all "$p" \
        || die "$(basename "$p") does not apply to $QEMU_TAG"
    git apply "$p"
    say "applied $(basename "$p")"
done

say "checking the qapi schema with QEMU's own parser"
python3 - "$SRC" <<'PY'
import sys
src = sys.argv[1]
sys.path.insert(0, src + "/scripts")
from qapi.parser import QAPISchemaParser


def exprs(path):
    return [dict(e) for e in QAPISchemaParser(path).exprs]


def find(items, kind, name):
    for item in items:
        if item.get(kind) == name:
            return item
    raise SystemExit("missing %s %s" % (kind, name))


char = exprs(src + "/qapi/char.json")
kinds = find(char, "enum", "ChardevBackendKind")["data"]
names = [k if isinstance(k, str) else k["name"] for k in kinds]
assert "eum-input" in names, "ChardevBackendKind has no eum-input member"
union = find(char, "union", "ChardevBackend")["data"]
assert union.get("eum-input") == "ChardevEumInputWrapper", union.get("eum-input")
opts = find(char, "struct", "ChardevEumInput")["data"]
assert "path" in opts, opts

audio = exprs(src + "/qapi/audio.json")
drivers = find(audio, "enum", "AudiodevDriver")["data"]
dnames = [d if isinstance(d, str) else d["name"] for d in drivers]
assert "wasapi" in dnames, "AudiodevDriver has no wasapi member"
aunion = find(audio, "union", "Audiodev")["data"]
assert aunion["wasapi"]["type"] == "AudiodevWasapiOptions", aunion["wasapi"]
print("qapi ok: chardev eum-input + audiodev wasapi present")
PY

say "checking the C sources are structurally sane"
python3 - "$SRC" <<'PY'
import sys
src = sys.argv[1]
for path in ("chardev/char-eum-input.c", "audio/wasapiaudio.c"):
    text = open(src + "/" + path, encoding="utf-8").read()
    assert text.count("{") == text.count("}"), path + ": unbalanced braces"
    assert text.count("(") == text.count(")"), path + ": unbalanced parens"
    assert "type_init(" in text, path + ": not registered with the type system"
    assert "???" not in text and "TODO" not in text, path + ": unfinished marker"
    print("ok:", path, len(text.splitlines()), "lines")
PY

say "PASS: patches apply to QEMU $QEMU_TAG and the schemas parse"
say "next: compile them (docs/11-qemu-fork-build.md). Not done here on purpose."
