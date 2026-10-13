#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build_root="${WAVE_DEPENDENCY_BUILD_DIR:-${repo_root}/build-deps}"
source_dir="${build_root}/qxmpp-src"
build_dir="${build_root}/qxmpp-build"
install_dir="${build_root}/qxmpp"
qxmpp_commit="4a2e6f122a334d17c577614f69d24000f1174ffc"
patch_files=(
    "${repo_root}/patches/qxmpp/0001-attach-incoming-s2s-socket.patch"
    "${repo_root}/patches/qxmpp/0002-accept-resource-response-to-bare-iq.patch"
)

mkdir -p "${build_root}"
if [[ ! -d "${source_dir}/.git" ]]; then
    git clone https://github.com/KDE/qxmpp.git "${source_dir}"
fi
git -C "${source_dir}" fetch --depth 1 origin "${qxmpp_commit}"
git -C "${source_dir}" checkout --detach "${qxmpp_commit}"

for patch_file in "${patch_files[@]}"; do
    if ! git -C "${source_dir}" apply --reverse --check "${patch_file}" >/dev/null 2>&1; then
        git -C "${source_dir}" apply --check "${patch_file}"
        git -C "${source_dir}" apply "${patch_file}"
    fi
done

cmake -S "${source_dir}" -B "${build_dir}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="${install_dir}" \
    -DBUILD_TESTING=OFF \
    -DBUILD_DOCUMENTATION=OFF \
    -DBUILD_DOCBOOK=OFF \
    -DBUILD_EXAMPLES=OFF \
    -DBUILD_OMEMO=OFF \
    -DWITH_GSTREAMER=OFF \
    -DWITH_ENCRYPTION=OFF
cmake --build "${build_dir}" -j 10
cmake --install "${build_dir}"

cat <<EOF
Wave's patched QXmpp is installed at:
  ${install_dir}

Configure Wave against it with:
  cmake --preset dev -DQXmppQt6_DIR=${install_dir}/lib/cmake/QXmppQt6
EOF
