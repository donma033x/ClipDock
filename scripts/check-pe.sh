#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
compiler=${MW:-.toolchain/llvm-mingw-20261202-msvcrt-ubuntu-22.04-x86_64}
exe=${1:-out/ClipDock.exe}
report=$("$compiler/bin/llvm-objdump" -p "$exe")
grep -q 'file format coff-x86-64' <<<"$report"
grep -q 'Magic.*020b' <<<"$report"
grep -q 'Subsystem.*(Windows GUI)' <<<"$report"
major=$(awk '/^MajorSubsystemVersion/ {print $2}' <<<"$report")
minor=$(awk '/^MinorSubsystemVersion/ {print $2}' <<<"$report")
[[ $major == 6 && ( $minor == 0 || $minor == 1 ) ]]
imports=$(awk '/DLL Name:/ {print tolower($3)}' <<<"$report" | sort -u)
printf '%s\n' "$imports"
grep -qx 'msvcrt.dll' <<<"$imports"
if grep -qvEx '(advapi32|comctl32|comdlg32|gdi32|kernel32|msvcrt|ole32|shell32|shlwapi|user32|wtsapi32)\.dll' <<<"$imports"; then
  echo 'Unexpected DLL dependency; review compatibility before shipping.' >&2
  exit 1
fi
