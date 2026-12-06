<img src="app/resources/icons/cine-encoder.svg" width="64" height="64" alt="">

# Cine Encoder

[![Platforms: Windows, Linux, macOS, Android](https://img.shields.io/badge/Platforms-Windows%20%7C%20Linux%20%7C%20macOS%20%7C%20Android-lightgrey.svg)](#platforms)
[![Latest desktop release](https://img.shields.io/github/v/release/CineEncoder/cine-encoder?label=Latest%20desktop%20release&color=red)](https://github.com/CineEncoder/cine-encoder/releases)
[![Total GitHub release downloads](https://img.shields.io/github/downloads/CineEncoder/cine-encoder/total?label=Downloads)](https://github.com/CineEncoder/cine-encoder/releases)
[![Support development](https://img.shields.io/badge/Support%20Development-PayPal-0070BA?logo=paypal)](https://paypal.me/CineEncoder?country.x=MD&locale.x=en_US)

Cine Encoder is a native video and audio converter for Windows, Linux and macOS.
Use it to prepare web deliveries, create editing intermediates, or convert a
folder of media with consistent export settings. The desktop apps share a
C++ encoding engine that calls FFmpeg libraries directly.

[Installation](#installation) · [Downloads](https://github.com/CineEncoder/cine-encoder/releases) ·
[Features](#features) · [Platforms](#platforms) ·
[Getting started](#getting-started) · [Build from source](#build-from-source) ·
[Android](#android-development)

[![Linux GTK CI](https://github.com/CineEncoder/cine-encoder/actions/workflows/linux-gtk.yml/badge.svg)](.github/workflows/linux-gtk.yml)
[![Windows WinUI CI](https://github.com/CineEncoder/cine-encoder/actions/workflows/windows-winui.yml/badge.svg)](.github/workflows/windows-winui.yml)
[![macOS AppKit CI](https://github.com/CineEncoder/cine-encoder/actions/workflows/macos-appkit.yml/badge.svg)](.github/workflows/macos-appkit.yml)

<details>
<summary>Cine Encoder on macOS</summary>

![Cine Encoder workspace on macOS](images/workspace.png)

</details>

## Features

- **Video encoding.** Set quality or bitrate, crop, resize, change frame rate
  and apply filters. Supported software encoders offer two-pass average
  bitrate encoding. Advanced settings expose encoder-specific FFmpeg options.
- **Audio and subtitles.** Select source tracks, import external audio or
  subtitles, and choose whether to encode, copy or omit tracks. Audio-only
  output is available.
- **Presets and batches.** Start with a built-in preset or save your own.
  Reorder jobs, choose output folders, pause or resume a batch, and inspect
  progress and logs. Finished outputs get unique names to avoid overwrites.
- **Media inspection.** Preview sources, inspect tracks and set per-file
  In/Out ranges before encoding. Preview and export can support different
  formats because they use different playback and encoding components.
- **Color and metadata.** Set color parameters and edit static HDR10 mastering
  metadata, including MaxCLL and MaxFALL. In stream copy, HDR edits affect
  supported container metadata without rewriting existing bitstream SEI.
  HDR10+ and Dolby Vision metadata editing are outside this workflow.

## Platforms

| Platform | Native frontend | Requirements and scope |
| --- | --- | --- |
| Windows | WinUI 3, C++/WinRT and XAML | Windows 10 1809 or later. Embedded preview uses Windows MediaPlayer. |
| Linux | GTK3 | GTK 3.22+, FFmpeg 5.1+ and GStreamer 1.10+. Embedded preview uses GStreamer. |
| macOS | AppKit and Objective-C++ | Development frontend with queue, presets, export settings, preview, track selection and trim. The bundle targets macOS 12+, with runtime compatibility also depending on the FFmpeg build. |
| Android | Kotlin and Jetpack Compose | [Separate development app](#android-development) for Android 10+ with its own export and queue workflows. |

The desktop frontends share the encoding engine. Their controls, playback
support and verification coverage differ. See the [frontend guide](docs/gui-frontends.md)
for platform-specific behavior.

## Formats and codecs

These are desktop export options. The installed FFmpeg build, destination
container and selected tracks determine which combinations work.

| Category | Options |
| --- | --- |
| Video | H.264/AVC, H.265/HEVC, VP9, AV1, MPEG-2, ProRes and DNxHR. XDCAM HD422 and XAVC presets are also available. |
| Audio | AAC, Opus, MP3, AC-3, E-AC-3, DTS, FLAC, Vorbis and 16-, 24- or 32-bit PCM. |
| Subtitle encoding | MP4 timed text, SubRip (SRT), ASS and WebVTT. |
| Video containers | Matroska, MP4, MOV, WebM, MXF, AVI and MPEG-TS. |
| Audio-only outputs | WAV, FLAC, MP3 and M4A. |

Stream copy avoids re-encoding compatible tracks. Hardware presets use NVIDIA
NVENC, Intel QSV or Linux VAAPI where the codec, FFmpeg build, device and driver
support them. Hardware encoding does not imply hardware decoding or filtering.

## Installation

Check [GitHub Releases](https://github.com/CineEncoder/cine-encoder/releases)
for desktop builds and release-specific requirements. Some releases use the
previous Qt interface. The instructions below describe the native frontends in
this repository. If a native package is unavailable for your platform, see
[Build from source](#build-from-source).

- **Windows:** For an unpackaged WinUI build, extract the entire directory and
  run `CineEncoder.exe`. Keep the DLLs and resources with the executable and
  install the matching Visual C++ Redistributable.
- **Linux:** Install GTK3, the matching FFmpeg shared libraries and GStreamer
  playback plugins. See the [Linux build instructions](#build-instructions-for-linux)
  for the CMake install command.
- **macOS:** A standalone installer, when available, installs
  `CineEncoder.app` into `/Applications`. A development bundle built locally
  uses the FFmpeg libraries from its build environment. See
  [Standalone macOS installer](#standalone-macos-installer) to build the package.
- **Android:** See the [Android build instructions](android/README.md#build)
  to build and install the development APK.

## Getting started

1. Add files with the file picker or drag them into the desktop workspace.
2. Choose a preset for the destination, then review the container, video and
   audio options in **Export Settings**.
3. Check the tracks in **Source** and use **Source Range** if you need to trim
   an individual file.
4. Choose an output folder and start the **Queue**. Open **Log** to inspect
   details if an export fails.

## Build from source

[Linux](#build-instructions-for-linux) · [macOS](#build-instructions-for-macos-development) ·
[Windows](#build-instructions-for-windows) · [Android](android/README.md#build)

### Build instructions for Linux

Linux uses **GTK3 (3.22+)**, C++17, FFmpeg **5.1+** shared libraries and
**GStreamer 1.10+** for embedded video/audio preview. Qt,
Qt Test, MediaInfo and the FFmpeg command-line tools are not needed to build or
run the application. Windows uses the native WinUI 3 frontend.

Install a C++17 compiler, CMake 3.16+, pkg-config and these development packages:

- Arch / Manjaro: `gtk3`, `ffmpeg`, `gstreamer`, `gst-plugins-base`,
  `gst-plugins-good`, `gst-plugins-bad`, `gst-plugins-ugly`, `gst-libav`,
  `cmake`, `ninja`, `pkgconf`, `gcc`.
- Debian / Ubuntu / Mint: `libgtk-3-dev`, `libavcodec-dev`, `libavformat-dev`,
  `libavutil-dev`, `libavfilter-dev`, `libswscale-dev`, `libswresample-dev`,
  `libgstreamer1.0-dev`, `libgstreamer-plugins-base1.0-dev`,
  `gstreamer1.0-plugins-base`, `gstreamer1.0-plugins-good`,
  `gstreamer1.0-plugins-bad`, `gstreamer1.0-plugins-ugly`, `gstreamer1.0-libav`,
  `cmake`, `ninja-build`, `pkg-config`, `g++`.
- Fedora: `gtk3-devel`, `ffmpeg-devel` (5.1+), `gstreamer1-devel`,
  `gstreamer1-plugins-base-devel`, `cmake`, `ninja-build`,
  `pkgconf-pkg-config`, `gcc-c++`; install GStreamer playback/codec plugins
  for the media formats you use.

GStreamer base plugins provide the player; additional codec plugins (including
the libav plugin) supply format support. A missing decoder is reported in the
preview and log. Preview playback does not need `ffplay` or create PNG files.

Older distribution releases need upgraded development packages. Hardware
encoding also needs the appropriate GPU driver and a compatible FFmpeg build.

```sh
cmake -S . -B builddir/gtk -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build builddir/gtk --parallel
ctest --test-dir builddir/gtk --output-on-failure
./builddir/gtk/cine_encoder
# Optional system installation:
sudo cmake --install builddir/gtk --prefix /usr/local
```

Files can be passed on the command line or dropped onto the queue. GTK selects
Wayland or X11 normally; no Qt platform flag is used. See
[the frontend notes](docs/gui-frontends.md) for features, configuration and tests.

### AppImage and Flatpak

Both recipes build the GTK app from the local checkout, including any local
source edits. Run the commands below from the repository root.

**AppImage (x86_64).** Build on Ubuntu 24.04 with appimage-builder 1.1.0
and the Ubuntu build dependencies. The recipe installs the sibling `AppRun`
script into the image. The image bundles GTK, FFmpeg and GStreamer and uses
the host's x86_64 glibc loader. Run it on a system with glibc 2.39 or newer
and `xdg-open` for links in the About dialog.

```sh
sudo apt install cmake ninja-build pkg-config g++ ubuntu-keyring \
  libgtk-3-dev libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev \
  libavcodec-dev libavformat-dev libavutil-dev libavfilter-dev \
  libswscale-dev libswresample-dev binutils desktop-file-utils fakeroot \
  libfuse2t64 patchelf squashfs-tools strace zsync
root=$(pwd)
out=$(mktemp -d /var/tmp/cine-appimage.XXXXXX)
version=$(awk -F '"' '/^#define CINE_ENCODER_VERSION / {print $2}' "$root/app/about.h")
image="CineEncoder-$version-x86_64.AppImage"
mkdir -p "$root/builddir/installers"
(cd "$out" && CINE_APPIMAGE_VERSION="$version" \
  appimage-builder --recipe "$root/packaging/linux/appimage/appimage-builder.yml") &&
mv -i -- "$out/$image" "$root/builddir/installers/"
```

Launch the image from the repository root. If FUSE is unavailable, append
`--appimage-extract-and-run`.

```sh
"./builddir/installers/$image"
```

**Flatpak.** Install Flatpak and flatpak-builder, and configure the Flathub
remote for your user account. Keep the build tree and export repository on a
filesystem that supports Unix permissions. The checkout and finished bundle
can stay on a separate drive.

```sh
work=$(mktemp -d /var/tmp/cine-encoder-flatpak.XXXXXX)
mkdir -p builddir/flatpak
flatpak-builder --user --disable-rofiles-fuse --install-deps-from=flathub \
  --default-branch=stable --state-dir="$work/state" \
  --repo="$work/repo" "$work/app" \
  packaging/linux/flatpak/io.github.CineEncoder.cine-encoder.yml &&
flatpak build-bundle --runtime-repo=https://dl.flathub.org/repo/flathub.flatpakrepo \
  "$work/repo" builddir/flatpak/CineEncoder.flatpak io.github.CineEncoder.cine-encoder stable
```

After the bundle is created, install it with
`flatpak install --user ./builddir/flatpak/CineEncoder.flatpak`.

The Flatpak uses the Freedesktop 25.08 runtime for GTK, GStreamer and FFmpeg.
Available codecs and hardware encoders depend on the runtime extensions and GPU
driver. Host file access lets the media browser read sources and write exports
beside them. The bundle does not include the runtime.

### Build instructions for macOS (development)

Use a Mac with Xcode command-line tools, CMake, pkg-config and FFmpeg 5.1 or
later development libraries. Use an FFmpeg build that targets Monterey for
execution on Monterey, and match its architecture to the application build.

On Monterey, install the Xcode command-line tools and wait for setup to finish:

```sh
xcode-select --install
```

Install [MacPorts for macOS 12 Monterey](https://www.macports.org/install.php).
Then open a new Terminal and install the build dependencies:

```sh
sudo /opt/local/bin/port selfupdate
sudo /opt/local/bin/port install cmake pkgconfig ffmpeg7
```

From the repository root, configure and build with the
[MacPorts FFmpeg 7 libraries](https://ports.macports.org/port/ffmpeg7/details/):

```sh
export PATH="/opt/local/bin:$PATH"
cmake -S . -B builddir/macos \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=12.0 \
  -DFFMPEG_ROOT=/opt/local/libexec/ffmpeg7
cmake --build builddir/macos --parallel
ctest --test-dir builddir/macos --output-on-failure
open "builddir/macos/CineEncoder.app"
```

To include the native workspace smoke test, run the following from a logged-in
macOS desktop session with the same FFmpeg and pkg-config setup. It writes
build, bundle and test output to `builddir/macos-verify/appkit-verification.log`
and startup, wide, compact and active queue PNGs to a fresh subdirectory under
`builddir/macos-verify/appkit-screenshots/`. The exact path is printed in the log.

```sh
FFMPEG_ROOT=/opt/local/libexec/ffmpeg7 bash tools/verify-macos-appkit.sh
```

The verification script also requires the `ffmpeg` or `ffmpeg7` command to
generate the video-and-audio and audio-only fixtures for the native fallback
preview tests. It reports a missing fixture instead of silently skipping those
scenarios.

The paths above assume the standard MacPorts prefix `/opt/local`. For another
FFmpeg installation, set `FFMPEG_ROOT` to its installation prefix or omit it if
pkg-config already finds the intended libraries. This bundle uses the installed
FFmpeg libraries.
The macOS CI workflow builds the bundle on macOS 15 and checks its 12.0
deployment target. Running on Monterey also requires a compatible FFmpeg build
and a separate runtime check on that OS.

The AppKit sources are under `app/macos`. `Application` owns startup and
shutdown, `Workspace` owns the encoding queue window, `Diagnostics` contains
the encoding log window, and `Resources` contains the bundle metadata.

### Standalone macOS packages

Build this package on a Mac with Xcode command-line tools, CMake and Python
3.8+. The build machine needs FFmpeg development libraries linked to x265
with 8-, 10- and 12-bit support. For the MacPorts setup above, use an active
`x265 +highdepth` (for an existing installation, run
`sudo port upgrade --enforce-variants x265 +highdepth`).

```sh
cmake -S . -B builddir/macos-release -DCMAKE_BUILD_TYPE=Release \
  -DFFMPEG_ROOT=/opt/local/libexec/ffmpeg7 -DCINE_MACOS_PACKAGE=ON
cmake --build builddir/macos-release --config Release --target macos_pkg
```

The installer is written under `builddir/macos-release/packages/Release/`.
It installs `CineEncoder.app` in `/Applications`. The packaging target
copies FFmpeg and its non-system dylib dependencies into
`Contents/Frameworks`, rewrites their Mach-O references, and refuses to
package the bundle unless the staged libraries encode sample frames in all
three depths. Installed users do not need FFmpeg on their PATH or MacPorts.
The original development bundle is left untouched.

Without signing identities, this produces a local test package (ad-hoc
signed app, unsigned installer). For distribution, set
`CINE_MACOS_APP_IDENTITY` to a Developer ID Application identity and
`CINE_MACOS_INSTALLER_IDENTITY` to a Developer ID Installer identity before
invoking the build target. Set `CINE_MACOS_NOTARY_PROFILE` to a configured
`notarytool` keychain profile to submit and staple the package during the build.
Include the notices and corresponding sources for the exact bundled dependency
builds in the release materials. For each supported architecture and the oldest
supported macOS version, install on a Mac without MacPorts and verify that the
app launches and exports real 10- and 12-bit files. The package probe tests
each included architecture on the build host, which must be able to run it.

#### Drag-to-install disk image

With the same configuration, build a disk image instead of the installer.

```sh
cmake --build builddir/macos-release --config Release --target macos_dmg
```

Open `CineEncoder-<version>.dmg` in the same output directory and drag
`CineEncoder.app` onto the Applications shortcut. The image contains the
standalone app with the same bundled dependencies and x265 checks as the
`.pkg`. The `macos_dmg` target does not build a `.pkg`.

For distribution, set `CINE_MACOS_APP_IDENTITY` to a Developer ID Application
identity. A Developer ID Installer identity is not used for DMG builds.
Set `CINE_MACOS_NOTARY_PROFILE` to notarize and staple the disk image.
Without an identity, the target produces an unsigned disk image containing an
ad-hoc signed app for local testing. Before releasing, mount the finished
image and verify that the app can be copied to Applications and launched on a
Mac without MacPorts.

### Build instructions for Windows

The Windows frontend uses **WinUI 3, C++/WinRT and XAML**, with the same native
FFmpeg backend as Linux. Requirements:

- Windows 10 **1809 / build 17763** or newer (including Windows 11).
- **Visual Studio 2019 16.11**, updated to its latest servicing release, with
  **MSVC v142** (14.29), **Desktop development with C++** and **Universal Windows
  Platform development**, including the C++ UWP tools and XAML/MSIX build support.
  Install Windows SDK **10.0.19041.0 or newer**. The frontend uses C++20 coroutines;
  earlier VS 2019 releases are not supported. VS 2022 can also use v142.
- CMake **3.21+**, Git, PowerShell and network access for vcpkg and NuGet packages.
- An **MSVC-compatible shared FFmpeg 5.1+ development build** for x64 (or ARM64),
  with `include`, `lib/avcodec.lib` and `bin/*.dll`, including dependent codec DLLs.
  MinGW C++ libraries cannot replace MSVC libraries.

From Developer PowerShell for VS 2019 in the repository root, build the shared
FFmpeg dependencies once. The overlay triplet selects v142 even when VS 2022 is
also installed; the recipe revision matches CI:

```powershell
git clone https://github.com/microsoft/vcpkg.git builddir/vcpkg
git -C builddir/vcpkg checkout 8f363bdc11359ede4bc51e5eb32a2617538049c8
./builddir/vcpkg/bootstrap-vcpkg.bat -disableMetrics
./builddir/vcpkg/vcpkg.exe install "ffmpeg[x264,x265,vpx,svt-av1,dav1d,nvcodec]:x64-windows-v142" "libvpx[highbitdepth]:x64-windows-v142" --overlay-ports=cmake/ports --overlay-triplets=cmake/triplets --host-triplet=x64-windows-v142
```

The FFmpeg `dav1d` feature provides software AV1 decoding for the WinUI preview.
`svt-av1` supplies the AV1 encoder.

Then build the application (Release/x64 by default):

```powershell
./tools/build-winui.ps1 -FFmpegRoot ./builddir/vcpkg/installed/x64-windows-v142
./builddir/winui-vs2019-v142-x64/bin/Release/CineEncoder.exe
```

If local script execution is disabled, invoke the script with
`powershell -ExecutionPolicy Bypass -File ./tools/build-winui.ps1 -FFmpegRoot ./builddir/vcpkg/installed/x64-windows-v142`.
An existing shared FFmpeg development installation can instead be passed as
`-FFmpegRoot C:/deps/ffmpeg`.

The script selects `Visual Studio 16 2019` and `v142`, builds WinUI and runs CTest.
Build directories include the VS version, toolset and architecture so they do
not reuse a CMake cache from a different compiler. For VS 2022 with v142, add
`-Generator "Visual Studio 17 2022"`; for v143, also add `-Toolset v143` and use
matching FFmpeg libraries. CMake forwards its selected toolset and Windows SDK
to the WinUI MSBuild project as well as the shared backend. The queue test needs
FFmpeg with libx264; libx265 and libvpx enable additional encoder tests.
Use `-SkipTests` when those test dependencies are unavailable. Cross-compiling
ARM64 from an x64 host also requires `-Architecture ARM64 -SkipTests` and ARM64
FFmpeg libraries (the `arm64-windows-v142` overlay triplet is provided).
The standalone Visual Studio project defaults to v142 and is
`app/winui/CineEncoder.vcxproj`; set the `FFMPEG_ROOT` environment variable
before opening it.

The output includes the Windows App SDK runtime and FFmpeg DLLs. Distribute the
**entire output folder**, including resource subdirectories and `.pri` files.
The matching [Microsoft Visual C++ Redistributable](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist)
is also required on the destination machine. Qt, MediaInfo, GStreamer and
FFmpeg command-line programs are not used by this Windows frontend.

Preview uses `MediaPlayerElement` / `MediaPlayer` for playback, audio and seeking.
Playback format support depends on Windows media components and installed
codecs, separately from the FFmpeg codecs used for encoding.

[Windows CI](.github/workflows/windows-winui.yml) uses the VS 2019 v142 compiler
installed on the VS 2022 runner for both FFmpeg and the application. It tests
the shared backend and starts the WinUI window; it does not test the VS 2019
IDE/MSBuild installation itself. For an optional
Inno Setup installer, build `packaging/windows/cine-encoder.iss` after the Release
build; override `BuildOutput` for a different output folder. See
[frontend notes](docs/gui-frontends.md) for controls, settings and migration limits.

### Build configurations and tests

Use a separate build directory with `-DCMAKE_BUILD_TYPE=Debug` for a Linux or
macOS debug build with a single-configuration generator. On Windows, pass
`-Configuration Debug` to the PowerShell build script.

The shared media tests generate their own fixtures through the library APIs.
Run CTest from a graphical session for GTK workspace coverage, or use Xvfb as
[Linux CI](.github/workflows/linux-gtk.yml) does. The macOS preview fixture
tests additionally use the FFmpeg command-line tool. Set `-DBUILD_TESTING=OFF`
to omit test targets. The test commands use `ctest --test-dir`
(CMake 3.20+). With an older supported CMake, run `ctest --output-on-failure`
from inside the build directory.

## Architecture and documentation

The native frontends live in `app/winui`, `app/gtk` and `app/macos`. They
submit jobs to the shared C++ code in `app/core`, which uses FFmpeg's libav
libraries for inspection, decoding, filtering, encoding and muxing. Preview
uses separate platform playback code. Android has its own build and media
pipeline.

- [Desktop frontend guide](docs/gui-frontends.md) — workspace controls,
  presets, platform differences and test coverage.
- [FFmpeg backend notes](docs/ffmpeg-backend.md) — job model, codec behavior,
  hardware support and HDR signaling.
- [CI workflows](.github/workflows/) — build and verification procedures for
  Windows, Linux, macOS and Android.

## Android development

The Android app imports multiple videos from the system file picker or from
another app's **Share** menu. Choose a preset for sharing, retaining detail or
aiming for an approximate file size. Use **Queue** to track and retry exports
and **Library** to play or share the results.

Android uses Media3/system codecs for compatible MP4 exports and bundled FFmpeg
for extended formats, including MKV, MOV, WebM, ProRes and DNxHR. It keeps a
persistent queue and saves finished videos to `Movies/Cine Encoder`. All media
processing runs on the device. The app works offline and requires no account.

It targets Android 10 and later and retains GPL-3.0-or-later. Desktop HDR editing
and multi-track features are not available in this development release;
re-encoded HDR is tone-mapped to SDR. Open the `android` directory in Android
Studio; see its [README](android/README.md) for build instructions and limits.

## Contributing

Use [GitHub Issues](https://github.com/CineEncoder/cine-encoder/issues) for bug
reports and feature requests. For encoding or playback problems, include the
app version, OS, selected preset, relevant log output and a shareable sample
if available. For frontend changes, identify the affected platform and describe
how you verified the workflow.

Desktop icon assets are generated from the Android brand mark. After changing
it, run `powershell -ExecutionPolicy Bypass -File tools/generate-app-icons.ps1`
on Windows to refresh the SVG, PNG and multi-resolution ICO files. Generated
assets are committed, so ordinary builds do not need the generator.

## License

GNU GPL v3 or later. See [LICENSE](LICENSE) and the
[Android licensing notes](android/README.md#licensing) for bundled dependencies.

## Credits and support

Cine Encoder was created by Oleg Kozhukharenko. See [AUTHORS](AUTHORS) for
project attribution.

[Support development](https://paypal.me/CineEncoder?country.x=MD&locale.x=en_US)
