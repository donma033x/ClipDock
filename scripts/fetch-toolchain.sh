#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
name=llvm-mingw-20261202-msvcrt-ubuntu-22.04-x86_64
sha=f3dc5a5eae99d9f4db82caba3905ff2212e1d04d39f84a0c5ce0447608b20917
mkdir -p .toolchain
work=$(mktemp -d .toolchain/fetch.XXXXXX)
trap 'rm -rf -- "$work"' EXIT
curl --fail --silent --show-error --location --retry 3 \
  "https://github.com/mstorsjo/llvm-mingw/releases/download/20261202/$name.tar.xz" \
  -o "$work/$name.tar.xz"
printf '%s  %s\n' "$sha" "$work/$name.tar.xz" | sha256sum --check
# Extract only after checking the upstream archive hash.
tar -xJf "$work/$name.tar.xz" -C "$work"
rm -rf -- ".toolchain/$name"
mv -- "$work/$name" .toolchain/
