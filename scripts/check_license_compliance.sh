#!/bin/sh
# check_license_compliance.sh SOURCE_DIR BUILD_DIR
# BroadcastDAW license policy: 100 % own code on native OS APIs.
#   1  sources: no GPL / LGPL / AGPL text or SPDX ids, no JUCE / Qt / Steinberg VST / ASIO SDK identifiers or files
#   2  build: no FetchContent / ExternalProject / find_package except Threads, no third_party sources compiled
#   3  binaries: every linked library is a system library (/usr/lib, /System/Library) — otool -L
set -u
SRC=${1:?source dir}
BLD=${2:?build dir}
fail=0
say() { printf '%s\n' "$*"; }

# tracked files only (git), else everything under the source dir except build trees
if git -C "$SRC" rev-parse >/dev/null 2>&1; then
    FILES=$(cd "$SRC" && git ls-files --cached --others --exclude-standard | grep -v '^build' | grep -v '^scripts/check_license_compliance\.')
else
    FILES=$(cd "$SRC" && find . -type f ! -path './build*' ! -path './.git/*' ! -name 'check_license_compliance.*' | sed 's|^\./||')
fi
n=$(printf '%s\n' "$FILES" | grep -c .)
say "sources scanned: $n file(s)"

# 1a copyleft markers (the policy documents name the licences; the scan covers code, build files and scripts)
CODE=$(printf '%s\n' "$FILES" | grep -E '\.(c|cc|cpp|cxx|h|hpp|hxx|mm|m|cmake|txt|sh|ps1|py)$|CMakeLists\.txt$')
hits=$(cd "$SRC" && printf '%s\n' "$CODE" | tr '\n' '\0' | xargs -0 grep -I -n -i -E 'GNU (Lesser |Affero )?General Public|SPDX-License-Identifier:.*(GPL|LGPL|AGPL)|\bAGPLv?3\b|\bLGPLv?[23]\b|\bGPLv?[23]\b' 2>/dev/null)
if [ -n "$hits" ]; then say "FAIL copyleft markers:"; say "$hits"; fail=1; else say "copyleft markers (GPL/LGPL/AGPL): 0"; fi

# 1b proprietary SDK / framework identifiers in code
hits=$(cd "$SRC" && printf '%s\n' "$CODE" | tr '\n' '\0' | xargs -0 grep -I -n -E 'JuceHeader|juce::|JUCE_|#include *[<"]Q[A-Z][A-Za-z]+[>"]|\bQObject\b|pluginterfaces/|public\.sdk|IAudioProcessor|AudioEffectX|asiosys\.h|asiodrvr|\bASIOInit\b|\bASIOCreateBuffers\b|iasiodrv\.h|Steinberg::' 2>/dev/null)
if [ -n "$hits" ]; then say "FAIL SDK identifiers:"; say "$hits"; fail=1; else say "JUCE / Qt / VST / ASIO SDK identifiers: 0"; fi

# 1c SDK files by name
hits=$(printf '%s\n' "$FILES" | grep -i -E '(^|/)(asio\.(h|cpp)|asiosys\.h|asiodrivers\.(h|cpp)|iasiodrv\.h|aeffect\.h|aeffectx\.h|vstplugmain|juce_[a-z_]+\.(h|cpp)|COPYING|COPYING\.LESSER)$|(^|/)(JUCE|vst3sdk|VST_SDK|ASIOSDK[0-9.]*|qt[0-9]*)(/|$)')
if [ -n "$hits" ]; then say "FAIL SDK / copyleft files:"; say "$hits"; fail=1; else say "SDK / copyleft files: 0"; fi

# 2 build system
hits=$(cd "$SRC" && grep -n -E 'FetchContent|ExternalProject|find_package\(' CMakeLists.txt tests/CMakeLists.txt | grep -v 'find_package(Threads REQUIRED)')
if [ -n "$hits" ]; then say "FAIL third-party build dependencies:"; say "$hits"; fail=1; else say "FetchContent / ExternalProject / foreign find_package: 0"; fi
hits=$(cd "$SRC" && grep -n 'third_party' CMakeLists.txt tests/CMakeLists.txt)
if [ -n "$hits" ]; then say "FAIL third_party sources in the build:"; say "$hits"; fail=1; else say "third_party sources compiled: 0"; fi

# 3 binaries
bins=0
for f in $(find "$BLD" -type f -perm -u+x \( -name 'broadcastdaw_cli' -o -name 'daw_testwav' -o -name 'daw_av_probe' -o -name 'test_*' -o -path '*BroadcastDAW.app/Contents/MacOS/*' \) 2>/dev/null); do
    bins=$((bins + 1))
    libs=$(otool -L "$f" 2>/dev/null | tail -n +2 | awk '{print $1}')
    bad=$(printf '%s\n' "$libs" | grep -v -E '^(/usr/lib/|/System/Library/)' | grep -v -E '^@rpath/libclang_rt\.(asan|ubsan)' | grep .)
    if [ -n "$bad" ]; then say "FAIL $f links non-system libraries:"; say "$bad"; fail=1; fi
done
if [ "$bins" -eq 0 ]; then say "FAIL no binaries found in $BLD"; fail=1; else say "binaries checked: $bins, non-system dependencies: $( [ $fail -eq 0 ] && echo 0 || echo see above)"; fi
for f in $(find "$BLD" -type f -perm -u+x -name 'broadcastdaw_cli' 2>/dev/null); do
    say "  $(basename "$f"): $(otool -L "$f" | tail -n +2 | awk '{print $1}' | sed 's|.*/||' | tr '\n' ' ')"
done

if [ $fail -eq 0 ]; then say "check_license_compliance: PASS"; exit 0; fi
say "check_license_compliance: FAIL"
exit 1
