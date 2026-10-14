#!/usr/bin/env bash
set -euo pipefail

readonly expected=ffe9875ee35a525f422eff3c1aaee2841f55d962
readonly tag=collabtext-wave-core-2026-10-11
readonly url=https://github.com/clintonthegeek/collabtext.git
root=$(cd "$(dirname "$0")/.." && pwd)
source_dir=${COLLABTEXT_SOURCE_DIR:-"$root/build-deps/collabtext-src"}
build_dir="$root/build-deps/collabtext-build"
prefix="$root/build-deps/collabtext"
new_clone=0

if [[ ! -d "$source_dir/.git" ]]; then
    mkdir -p "$(dirname "$source_dir")"
    git clone --no-checkout "$url" "$source_dir"
    new_clone=1
fi
git -C "$source_dir" fetch --tags origin "$tag"
actual=$(git -C "$source_dir" rev-parse "$tag^{commit}")
if [[ "$actual" != "$expected" ]]; then
    echo "refusing CollabText source: $tag resolves to $actual, expected $expected" >&2
    exit 1
fi
if [[ "$new_clone" == 1 ]]; then
    git -C "$source_dir" checkout --detach "$expected"
fi
if [[ -n "$(git -C "$source_dir" status --porcelain)" ]]; then
    echo "refusing dirty CollabText source tree: $source_dir" >&2
    exit 1
fi
git -C "$source_dir" checkout --detach "$expected"
cmake -S "$source_dir" -B "$build_dir" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$prefix" \
    -DCOLLABTEXT_BUILD_TESTS=OFF \
    -DCOLLABTEXT_BUILD_QT=OFF \
    -DCOLLABTEXT_BUILD_APPS=OFF \
    -DCOLLABTEXT_BUILD_FILE_TRANSPORT=OFF
cmake --build "$build_dir" --target collabtext_core -j 10
cmake --install "$build_dir"
echo "Pinned CollabText Core installed under $prefix"
