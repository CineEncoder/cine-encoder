#!/usr/bin/env bash
# Build shared FFmpeg libraries for NVIDIA drivers exposing NVENC API 13.0.
# Everything is installed inside the project; no system packages are replaced.
set -euo pipefail

project_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
build_dir="$project_dir/builddir/nvenc-compat"
prefix="$build_dir/install"
sources="$build_dir/sources"
jobs=${JOBS:-4}
mkdir -p "$sources" "$prefix"

fetch() {
    local url=$1 archive=$2 checksum=$3
    if [[ ! -f "$sources/$archive" ]]; then
        curl --fail --location --retry 2 "$url" -o "$sources/$archive.part"
        mv -- "$sources/$archive.part" "$sources/$archive"
    fi
    printf '%s  %s\n' "$checksum" "$sources/$archive" | sha256sum --check --status
}

fetch https://ffmpeg.org/releases/ffmpeg-9.0.1.tar.xz ffmpeg-9.0.1.tar.xz \
    cf38e0e28c7e5605942c4a77755349b0145804a397af37eb1fb4c77cb237f635
fetch https://github.com/FFmpeg/nv-codec-headers/archive/refs/tags/n13.0.19.0.tar.gz nv-codec-headers-13.0.19.0.tar.gz \
    86d15d1a7c0ac73a0eafdfc57bebfeba7da8264595bf531cf4d8db1c22940116

export PATH="$prefix/bin:$PATH"
export PKG_CONFIG_PATH="$prefix/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"

if ! command -v nasm >/dev/null; then
    fetch https://www.nasm.us/pub/nasm/releasebuilds/2.16.03/nasm-2.16.03.tar.xz nasm-2.16.03.tar.xz \
        1412a1c760bbd05db026b6c0d1657affd6631cd0a63cddb6f73cc6d4aa616148
    tar -xf "$sources/nasm-2.16.03.tar.xz" -C "$sources"
    (
        cd "$sources/nasm-2.16.03"
        ./configure --prefix="$prefix"
        make -j"$jobs"
        make install
    )
fi

tar -xf "$sources/nv-codec-headers-13.0.19.0.tar.gz" -C "$sources"
make -C "$sources/nv-codec-headers-n13.0.19.0" install PREFIX="$prefix"
if [[ ! -d "$sources/ffmpeg-9.0.1" ]]; then
    tar -xf "$sources/ffmpeg-9.0.1.tar.xz" -C "$sources"
fi
cd "$sources/ffmpeg-9.0.1"
./configure --prefix="$prefix" \
    --enable-shared --disable-static --disable-programs --disable-doc \
    --disable-debug --disable-avdevice --enable-rpath --enable-gpl \
    --enable-libx264 --enable-libx265 --enable-libvpx --enable-libsvtav1 \
    --enable-libopus --enable-libvorbis --enable-libsoxr --enable-libzimg \
    --enable-libvpl --enable-gnutls --enable-nvenc
make -j"$jobs"
make install
printf '\nFFmpeg installed in %s\nRerun CMake or qmake and rebuild Cine Encoder.\n' "$prefix"
