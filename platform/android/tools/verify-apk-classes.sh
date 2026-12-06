#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# verify-apk-classes.sh - assert that the launcher's application classes are
# defined in the APK's classes*.dex.
#
# Audit finding B1 (v0.1.0): the Android module built without a Kotlin
# compiler, so `assembleDebug` produced an APK whose DEX contained no
# org.myoxmyox.launcher classes - installable (manifest + resources + native
# libs were present) but crashing on start because the manifest references
# activities that do not exist. CI was green anyway.
#
# Wired into the CI android job and the android-release workflow so an APK
# without application classes can never pass CI or be published again.
#
# Usage: verify-apk-classes.sh [path/to/app-debug.apk]
#        (default: app/build/outputs/apk/debug/app-debug.apk next to this
#         script's module; run from CI with `working-directory:
#         platform/android`)

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APK="${1:-$SCRIPT_DIR/../app/build/outputs/apk/debug/app-debug.apk}"

# Application classes that MUST be defined in the DEX (class descriptors).
required=(
    'Lorg/myoxmyox/launcher/MainActivity;'
    'Lorg/myoxmyox/launcher/GameActivity;'
    'Lorg/myoxmyox/launcher/MyxNative;'
)

if [ ! -f "$APK" ]; then
    echo "ERROR: APK not found: $APK" >&2
    echo "Build it first: (cd platform/android && gradle assembleDebug)" >&2
    exit 1
fi

# --- locate dexdump (ships with the Android build-tools) --------------------
SDK_ROOT="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}"
DEXDUMP=""
if command -v dexdump >/dev/null 2>&1; then
    DEXDUMP="dexdump"
elif [ -n "$SDK_ROOT" ] && [ -d "$SDK_ROOT/build-tools" ]; then
    newest="$(ls -1d "$SDK_ROOT"/build-tools/*/dexdump 2>/dev/null | sort -V | tail -n 1 || true)"
    [ -n "$newest" ] && DEXDUMP="$newest"
fi

# --- extract all DEX files (minSdk 24 = native multidex possible) -----------
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
unzip -q -o "$APK" 'classes*.dex' -d "$work"
dexes=("$work"/classes*.dex)
if [ ! -e "${dexes[0]}" ]; then
    echo "FAIL: $APK contains no classes*.dex at all" >&2
    exit 1
fi

# --- disassemble each DEX once (avoids SIGPIPE races with grep -q) ----------
# dexdump output is the authoritative per-dex verdict. A string-table scan
# can find references as well as definitions, so it is only a best-effort
# local fallback. CI/release set VERIFY_APK_REQUIRE_DEXDUMP=1 to fail closed.
dump_dir="$work/dumps"
mkdir -p "$dump_dir"
dumped=0
for dex in "${dexes[@]}"; do
    dump="$dump_dir/$(basename "$dex").txt"
    if [ -n "$DEXDUMP" ] && "$DEXDUMP" -d "$dex" >"$dump" 2>/dev/null && [ -s "$dump" ]; then
        dumped=$((dumped + 1))
    else
        rm -f "$dump"
    fi
done
if [ "${VERIFY_APK_REQUIRE_DEXDUMP:-0}" = "1" ] && [ "$dumped" -ne "${#dexes[@]}" ]; then
    echo "FAIL: strict verification requires dexdump to successfully inspect every DEX file" >&2
    echo "       inspected: $dumped/${#dexes[@]}" >&2
    echo "       install Android build-tools or unset VERIFY_APK_REQUIRE_DEXDUMP for local best-effort mode" >&2
    exit 1
fi

if [ "$dumped" -eq "${#dexes[@]}" ]; then
    echo "dexdump disassembled $dumped/${#dexes[@]} DEX file(s): $DEXDUMP"
else
    echo "WARNING: dexdump unavailable or failed; using best-effort DEX string-table scan" >&2
fi

# dexdump pads and indents its "Class descriptor" label differently across
# versions, so match the quoted descriptor after a whitespace-tolerant label,
# not a byte-exact line.
dex_has_class() {  # dex_has_class <dex-file> <class-descriptor>
    local dex="$1" cls="$2"
    local dump="$dump_dir/$(basename "$dex").txt"
    if [ -f "$dump" ]; then
        grep -qE "[[:space:]]*Class descriptor[[:space:]]*:[[:space:]]*'$cls'" "$dump"
    else
        grep -qaF "$cls" "$dex" >/dev/null 2>&1
    fi
}

missing=0
for cls in "${required[@]}"; do
    found=0
    for dex in "${dexes[@]}"; do
        if dex_has_class "$dex" "$cls"; then
            src="dexdump"
            [ ! -f "$dump_dir/$(basename "$dex").txt" ] && src="string scan"
            echo "OK      $cls  ($(basename "$dex"), $src)"
            found=1
            break
        fi
    done
    if [ "$found" -ne 1 ]; then
        echo "MISSING $cls  (audit B1: APK built without application classes)" >&2
        missing=1
    fi
done

if [ "$missing" -ne 0 ]; then
    echo "FAIL: application classes missing from DEX of $APK" >&2
    echo "--- diagnostics: myoxmyox classes actually defined in the DEX ---" >&2
    for dump in "$dump_dir"/*.txt; do
        [ -f "$dump" ] || continue
        echo "[$(basename "$dump")]" >&2
        grep -E "[[:space:]]*Class descriptor[[:space:]]*:.*myoxmyox" "$dump" | head -30 >&2 || echo "(none)" >&2
    done
    echo "---------------------------------------------------------------" >&2
    exit 1
fi

echo "PASS: all ${#required[@]} application classes are present in $APK"
