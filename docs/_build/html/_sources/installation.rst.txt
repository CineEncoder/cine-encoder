Installation
============

Windows
-------

Use the WinUI installer on Windows 10 version 1809 (build 17763) or later,
including Windows 11. For an unpackaged build, keep the entire Release
directory together and run ``CineEncoder.exe``. The target system needs the
matching Microsoft Visual C++ Redistributable.

Linux
-----

Install the distribution package if one is available for your system. The
GTK frontend uses GTK 3.22+, FFmpeg 5.1+ shared libraries and GStreamer 1.10+
with playback plugins. Distribution recipes and the desktop entry are under
``packaging/linux/``. To install a local build, follow :doc:`build` and run
``cmake --install builddir/gtk`` with permission to write to the install prefix.

macOS
-----

The AppKit bundle targets macOS Monterey (12.0) and later. The standalone
installer places ``CineEncoder.app`` in ``/Applications``. A local development
build uses the FFmpeg libraries from its build environment. Both the app and
its libraries must support the target macOS version and architecture.
