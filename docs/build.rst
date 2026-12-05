=================
Build from source
=================

|

Operating system: Linux x86_64

|

Current source builds require Qt 5.15 and FFmpeg 5.1 or newer.
The ffmpeg executable is not used by the application.

Install dependencies:

- Arch Linux / Manjaro: pkgconf, ffmpeg>=5.1, mkvtoolnix-cli,
  qt5-base, qt5-multimedia, qt5-svg, qt5-x11extras, libmediainfo, libxext.
- Debian / Ubuntu: pkg-config, libavcodec-dev, libavformat-dev, libavutil-dev,
  libavfilter-dev, libswscale-dev, libswresample-dev, mkvtoolnix,
  qt5-qmake, qtbase5-dev, qtmultimedia5-dev, libqt5svg5-dev,
  libqt5x11extras5-dev, libmediainfo-dev, libxext-dev.
- Fedora / CentOS with a suitable FFmpeg repository: pkgconf-pkg-config,
  ffmpeg-devel>=5.1, mkvtoolnix, qt5-qtbase-devel, qt5-qtmultimedia-devel,
  qt5-qtsvg-devel, qt5-qtx11extras-devel, libmediainfo-devel, libXext-devel.

Older distributions need upgraded development libraries. Runtime FFmpeg shared
libraries must match the ABI used at build time. MKVToolNix is still used for HDR
metadata editing.

CMake build and integration tests:

.. code-block:: sh

 cmake -S . -B builddir/libav -DCMAKE_BUILD_TYPE=Release
 cmake --build builddir/libav --parallel
 ctest --test-dir builddir/libav --output-on-failure

The tests generate raw media fixtures without ffmpeg or ffprobe. Use
-DBUILD_TESTING=OFF to omit the Qt Test dependency.

Buld package:

.. code-block:: INI

 mkdir build
 cd build
 git clone https://github.com/CineEncoder/cine-encoder.git
 cd cine-encoder
 qmake-qt5 -o builddir/Makefile app/cine_encoder.pro -spec linux-g++ CONFIG+=qtquickcompiler (or for Debian:  /usr/lib/qt5/bin/qmake -o builddir/Makefile app/cine_encoder.pro -spec linux-g++)
 cd builddir
 make
