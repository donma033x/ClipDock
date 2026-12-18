#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
version=$(sed -nE 's/^#define[[:space:]]+CLIPDOCK_VERSION[[:space:]]+L"([0-9]+\.[0-9]+\.[0-9]+)".*/\1/p' src/common.h)
if [[ ! "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
  echo 'Could not read ClipDock version' >&2
  exit 1
fi
if [[ ${GITHUB_REF_TYPE:-} == tag && ${GITHUB_REF_NAME:-} != "v$version" ]]; then
  echo "Tag must match the application version (v$version)" >&2
  exit 1
fi
mkdir -p dist
cp -- out/ClipDock.exe README.txt clipdock.ini.sample dist/
cd dist
zip_name="ClipDock-$version-win7-x64.zip"
rm -f -- "$zip_name"
zip -q -X "$zip_name" ClipDock.exe README.txt clipdock.ini.sample
unzip -t "$zip_name"
sha256sum ClipDock.exe "$zip_name" | tee SHA256SUMS.txt
