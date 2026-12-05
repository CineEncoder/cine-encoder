# FFmpeg library backend

Media inspection and encoding use the same bounded input probing limits:
32 MiB of packets and 30 seconds of stream timestamps. This lets high-bitrate
MPEG-TS sources reveal delayed AAC headers before copying audio to MKV/MP4.
Explicit input AVOptions can override these defaults. Cancellation remains
available while probing; inspection also retains its wall-clock deadline.

Encoding, stream conversion, remuxing and thumbnails use the FFmpeg C APIs
directly. Neither `ffmpeg` nor `ffprobe` is launched by the application.
HDR metadata also uses the library APIs; `mkvpropedit`/MKVToolNix is not required
on the desktop. The desktop frontends encode to a private file in the chosen output
format and publish it only after successful completion. There is no intermediate
MKV editing/remuxing stage. Windows uses WinUI 3, Linux uses GTK3 and macOS uses AppKit, described
in [gui-frontends.md](gui-frontends.md).

The shared `EncodingSettings` and codec tables construct `cine::Job` values.
WinUI and AppKit submit them through `cine::Queue`. GTK uses its own queue controller. The job owns input paths, numeric stream selections,
copy/encode modes, pass and field-order enums, trimming limits and output settings.
Metadata and disposition belong to each selected stream. There is no command-line
builder or argument parser. GTK and WinUI use the same portable XML preset
format with validation and atomic replacement.

`HdrMetadata` holds optional mastering chromaticity, minimum/maximum luminance,
MaxCLL and MaxFALL. Missing values preserve the source. The worker writes these
to libavformat stream side data (MKV and MP4/MOV), and passes them to encoder
contexts and frames where supported. Software H.265 also receives native x265
AVOptions for compatibility with older FFmpeg versions. No external process is
used. Copy mode can edit container HDR fields without changing compressed video
packets; it does not rewrite HDR SEI already embedded in the bitstream. Re-encode
with a capable encoder when both container and bitstream values must change.

This handles static HDR10 mastering metadata, not HDR10+ or Dolby Vision editing.
Bitstream HDR support depends on the encoder, FFmpeg build and hardware driver;
container metadata does not require libx265. MKV/MP4 round trips, source metadata
preservation and one/two-pass HEVC SEI are covered by `hdr_integration`.

Strings are used for the library's native AVOptions, codec/format names and
libavfilter expressions. Paths and metadata are passed as complete values,
preserving spaces, quotes and Unicode without shell escaping or substitutions.
The log describes the job and forwards library diagnostics instead of reconstructing
an FFmpeg command. Invalid selections and unrecognized AVOptions fail explicitly.

`cine::Worker` owns all demuxer, decoder, filter, encoder and muxer contexts on
a background thread. It drains decoders, filter graphs and encoders at EOF,
rescales timestamps for each output stream, and reports progress numerically.
Library diagnostics are forwarded through callbacks and consumed by UI timers. Pause uses a
condition variable; cancellation also interrupts libavformat I/O and wakes a
paused worker. Destruction waits for the worker before releasing its resources.
First-pass statistics use an isolated temporary directory shared by both passes.

Video and audio processing use libavfilter, including scaling, frame-rate
conversion, color filters, audio resampling and channel conversion. Decode and
filters run on the CPU. NVENC accepts software frames; QSV and VAAPI use a
hardware device and upload filtered frames before encoding. These paths require
the corresponding encoder in the linked FFmpeg build and functioning GPU
drivers. A missing encoder/device produces an error without switching codecs.
GPU decoding and GPU scaling from the former CLI presets are not used.

Thumbnails decode and seek through libavformat/libavcodec, resize with libswscale
and return RGB data or save PNG using libavcodec. This remains available as a
backend API; active video previews use GStreamer (GTK) and Windows MediaPlayer
(WinUI), with no thumbnail/PNG extraction. Inspection runs off the UI thread on
both platforms. The thumbnail API uses the last decodable frame beyond EOF.

## Building and deployment

Use FFmpeg 5.1 or newer. Linux uses C++17, GTK3 3.22+ and GStreamer; CMake
finds the six FFmpeg development libraries through pkg-config. Windows uses
MSVC and WinUI 3 / C++/WinRT (C++20 for the frontend, C++17 for the shared core).
`tools/build-winui.ps1 -FFmpegRoot C:/deps/ffmpeg` builds with a Visual Studio
generator and the WinUI MSBuild project. qmake is retired.

FFMPEG_ROOT must contain matching headers, MSVC import libraries and DLLs for
Windows. The shared libraries deployed with the application must match the
build's ABI. Windows builds copy FFmpeg DLLs **and their transitive dependencies**
from `FFMPEG_ROOT/bin`, together with the Windows App SDK runtime. Deploy the
entire output tree, including resources, and install the Visual C++ Redistributable.
The Inno Setup template packages this tree without Qt or MediaInfo dependencies.

### NVIDIA 580 drivers and NVENC API compatibility

The NVENC SDK used to **build libavcodec** must be supported by the installed
driver. A registered `hevc_nvenc` encoder alone does not establish compatibility.
For example, a library built with SDK 13.1 fails on a driver exposing API 13.0;
FFmpeg returns `ENOSYS` and logs the required/found versions. The application
includes these library diagnostics in its error message.

NVIDIA's 580 branch is the last Linux branch supporting Maxwell, Pascal and
Volta GPUs. For these devices, build FFmpeg with compatible SDK headers instead
of requiring a newer driver:

```sh
bash tools/build-ffmpeg-nvenc13.sh
```

The helper pins FFmpeg 9.0.1 and nv-codec-headers 13.0.19.0, verifies downloaded
archives, and builds shared libraries in `builddir/nvenc-compat/install`. It also
builds a local NASM if necessary. It needs a C compiler, make, pkg-config, curl,
and development packages for x264, x265, libvpx, SVT-AV1, Opus, Vorbis, soxr,
zimg, oneVPL and GnuTLS. It does not modify the system FFmpeg or driver.

A fresh Linux CMake configuration automatically detects this local installation.
To select another installation, set `FFMPEG_ROOT` in the environment or pass
`-DFFMPEG_ROOT=/path` to CMake. Rerun the build
configuration and rebuild after changing libraries. An existing CMake cache can
be switched explicitly with `-DFFMPEG_ROOT="$PWD/builddir/nvenc-compat/install"`.

References: [NVIDIA legacy GPU support](https://nvidia.custhelp.com/app/answers/detail/a_id/3142),
[SDK 13.0 driver requirements](https://github.com/FFmpeg/nv-codec-headers/blob/n13.0.19.0/README).

### Software HEVC at 8, 10 and 12 bits on Windows

FFmpeg needs `--enable-gpl --enable-libx265` and a combined x265 library that exposes all
three bit depths. An 8-bit-only x265 DLL cannot encode Main 10 or Main 12.
On x64 Windows, build the combined DLL and MSVC development files from an x265
source checkout:

```powershell
./tools/build-x265-multilib.ps1 -X265Source C:/src/x265 -Nasm C:/tools/nasm.exe
```

The script installs into `builddir/x265-multilib-v142/install`. Pass
`-BuildName x265-4.3-multilib` to keep a second x265 version in a separate
build directory, for example when an FFmpeg update changes the x265 API. Use that
prefix when configuring an MSVC-compatible shared FFmpeg build, so its
`pkg-config` lookup for x265 resolves to the multilib package. Pass the resulting
FFmpeg installation to Cine Encoder as `FFMPEG_ROOT`. To test an existing
shared FFmpeg without rebuilding it, use an isolated DLL directory and only
substitute x265 when the DLL name and x265 API build number match. For WinUI,
`build-winui.ps1` can check the x265 API numbers in both development prefixes
and stage the replacement in the application directory:

```powershell
./tools/build-winui.ps1 -BuildName winui-multilib -FFmpegRoot C:/path/to/ffmpeg `
  -X265MultilibRoot ./builddir/x265-multilib-v142/install
```

With the intended FFmpeg DLL directory first in `PATH`, set
`CINE_TEST_X265_MULTILIB=1` and run the `encoding_choices` test. It encodes HEVC
in all three depths and checks the resulting pixel formats.

### Software VP9 at 10 bits on Windows

Install `libvpx[highbitdepth]` alongside the FFmpeg port with its `vpx` feature:

```powershell
vcpkg install 'ffmpeg[x264,x265,vpx,svt-av1,dav1d,nvcodec]:x64-windows-v142' 'libvpx[highbitdepth]:x64-windows-v142' --overlay-ports=cmake/ports --overlay-triplets=cmake/triplets
```

The MSVC libvpx port supplies a static library, so rebuild FFmpeg against that
library. With the resulting runtime first in `PATH`, set
`CINE_TEST_VP9_HIGHBITDEPTH=1` and run `encoding_choices` to verify that an
encoded VP9 file is actually `yuv420p10le`.

The `dav1d` feature supplies software AV1 decoding for WinUI preview. Set
`CINE_TEST_AV1_PREVIEW=1` when running `winui_queue_smoke` to verify playback
and seeking on a 10-bit AV1 fixture encoded with SVT-AV1.

To keep the new WinUI build beside an existing one, pass a distinct build name:

```powershell
./tools/build-winui.ps1 -BuildName winui-vp9-10bit -FFmpegRoot C:/path/to/ffmpeg
```

[Upstream x265 multilib build](https://github.com/videolan/x265/blob/master/build/linux/multilib.sh)

### SVT-AV1 and VAAPI

The Windows workflow requests the FFmpeg port's `svt-av1` feature and
requires a successful 10-bit encode via `CINE_TEST_SVT_AV1=1`.

For VAAPI, Cine Encoder uses FFmpeg's default device selection unless
`CINE_VAAPI_DEVICE` is set. On Linux, select a render node explicitly on
multi-GPU systems:

```sh
vainfo --display drm --device /dev/dri/renderD129
CINE_VAAPI_DEVICE=/dev/dri/renderD129 cine_encoder
```

The selected GPU and driver must expose an H.264 encode entry point, and the
loaded FFmpeg libraries must provide `h264_vaapi`. To verify the entire
upload and encoding path on that machine, run:

```sh
CINE_TEST_VAAPI=1 CINE_VAAPI_DEVICE=/dev/dri/renderD129 \
  ctest --test-dir builddir/linux -R '^encoding_choices$' --output-on-failure
```

### Integration tests

The standard C++ integration suite creates raw Y4M, WAV and SRT fixtures without CLI tools.
It checks decodeable output, frame counts, duration, metadata, stream selection,
external audio/subtitles, filtering, remuxing, standalone tracks, two-pass
statistics, metadata with spaces/quotes/Unicode, optional and repeated stream
selections, thumbnails, errors, input protection and pause/cancel/reuse.

`desktop_queue` additionally tests the WinUI controller, presets and output publication
on both platforms. `winui_startup` checks window startup on Windows. Optional codec cases are
skipped when that encoder is absent. GPU execution needs separate hardware tests.
The Windows x64 package builds FFmpeg with NVENC SDK 12.2 headers via the
`ffnvcodec` overlay. This requires NVIDIA driver 551.76 or newer on Windows
and a GPU that supports the selected codec and bit depth.
Windows CI sets `CINE_TEST_NVENC_ENCODERS=1` to verify that the packaged
FFmpeg exposes the H.264 and HEVC encoders. On an NVIDIA machine with HEVC
Main 10 support, set `CINE_TEST_NVENC=1` and run the `encoding_choices` test
to encode and verify H.264 8-bit, HEVC 8-bit, and HEVC 10-bit outputs.

API reference: [FFmpeg transcoding example](https://ffmpeg.org/doxygen/trunk/transcoding_8c-example.html).
