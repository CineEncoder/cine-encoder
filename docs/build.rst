=================
Build from source
=================

Linux
-----

Linux uses GTK3 3.22+, C++17, CMake 3.16+, FFmpeg 5.1+ and GStreamer 1.10+
development libraries. Embedded video/audio preview uses GStreamer.
The shared desktop engine calls FFmpeg libraries directly.

Dependencies:

- Arch / Manjaro: gtk3, ffmpeg, gstreamer, gst-plugins-base, gst-plugins-good,
  gst-libav, cmake, ninja, pkgconf, gcc.
- Debian / Ubuntu: libgtk-3-dev, libavcodec-dev, libavformat-dev, libavutil-dev,
  libavfilter-dev, libswscale-dev, libswresample-dev, cmake, ninja-build,
  pkg-config, g++, libgstreamer1.0-dev, libgstreamer-plugins-base1.0-dev,
  gstreamer1.0-plugins-base, gstreamer1.0-plugins-good, gstreamer1.0-libav.
- Fedora: gtk3-devel, ffmpeg-devel (5.1+), gstreamer1-devel,
  gstreamer1-plugins-base-devel, gstreamer1-plugins-good, gstreamer1-libav,
  cmake, ninja-build, pkgconf-pkg-config, gcc-c++.

Install the bad/ugly GStreamer plugin sets for additional preview formats.
Preview decoding stays in memory and does not generate PNG files.

.. code-block:: sh

 cmake -S . -B builddir/gtk -G Ninja -DCMAKE_BUILD_TYPE=Release
 cmake --build builddir/gtk --parallel
 ctest --test-dir builddir/gtk --output-on-failure
 ./builddir/gtk/cine_encoder

Set -DBUILD_TESTING=OFF to omit tests. Set -DFFMPEG_ROOT=/path/to/install to
select a matching FFmpeg shared-library installation. GTK supports both Wayland
and X11; do not pass the former Qt ``-platform xcb`` argument.

Windows
-------

On Windows, use Windows 10 1809 (build 17763) or later and Visual Studio 2019
16.11 with its latest servicing updates. Install MSVC v142 (14.29), Windows SDK
10.0.19041.0 or newer, Desktop development with C++ and Universal Windows Platform
development, including C++ and XAML/MSIX build tools. Use CMake 3.21+.
The WinUI frontend uses C++20 coroutines; the shared media library uses C++17.
NuGet restores the pinned Windows App SDK and C++/WinRT packages.

.. code-block:: powershell

 ./tools/build-winui.ps1 -FFmpegRoot C:/deps/ffmpeg
 ./builddir/winui-vs2019-v142-x64/bin/Release/CineEncoder.exe

FFmpegRoot must contain MSVC-compatible FFmpeg 5.1+ headers, import libraries
and shared DLLs (including their dependencies). CMake must use a Visual Studio
generator; MinGW and qmake builds are retired. The standalone Visual Studio
project is app/winui/CineEncoder.vcxproj and accepts FFMPEG_ROOT from the environment.
The script defaults to the Visual Studio 16 2019 generator and v142. Add
``-Generator "Visual Studio 17 2022"`` to use VS 2022 with v142, or also
``-Toolset v143`` to select its newer compiler. Each VS/toolset/architecture
combination uses its own build folder. The CMake backend and WinUI MSBuild project
use the same toolset and Windows SDK.

For FFmpeg built with v142, follow the vcpkg commands in README.md. The provided
``cmake/triplets/x64-windows-v142.cmake`` and ``arm64-windows-v142.cmake`` select
shared libraries and the VS 2019 compiler even with multiple VS versions installed.

Distribute the entire output folder, including the self-contained Windows App SDK
runtime and resources. Install the matching Microsoft Visual C++ Redistributable
on the destination machine. To create an installer from the Release build,
compile ``packaging/windows/cine-encoder.iss`` with Inno Setup 6.

macOS
-----

Install the Xcode command-line tools, CMake, pkg-config and FFmpeg 5.1+
development libraries. For a MacPorts installation of ``cmake pkgconfig ffmpeg7``:

.. code-block:: sh

   export PATH="/opt/local/bin:$PATH"
   cmake -S . -B builddir/macos -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_DEPLOYMENT_TARGET=12.0 -DFFMPEG_ROOT=/opt/local/libexec/ffmpeg7
   cmake --build builddir/macos --parallel
   ctest --test-dir builddir/macos --output-on-failure
   open builddir/macos/CineEncoder.app

For FFmpeg build variants, standalone macOS packaging and platform-specific
verification, see the `repository build guide <https://github.com/CineEncoder/cine-encoder/blob/develop/README.md#build-from-source>`_.
