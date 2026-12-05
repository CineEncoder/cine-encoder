# FFmpeg library backend

Encoding, stream conversion, remuxing and thumbnails use the FFmpeg C APIs
directly. Neither `ffmpeg` nor `ffprobe` is launched by the application.
`mkvpropedit` remains an external tool in the existing HDR metadata workflow.

`Encoder` and `EncoderStream` construct `FFmpegJob` directly from the UI settings
and structured codec tables. The job owns input paths, numeric stream selections,
copy/encode modes, pass and field-order enums, trimming limits and output settings.
Metadata and disposition belong to each selected stream. There is no command-line
builder or argument parser. Existing saved presets retain their UI parameter format.

Strings are used for the library's native AVOptions, codec/format names and
libavfilter expressions. Paths and metadata are passed as complete values,
preserving spaces, quotes and Unicode without shell escaping or substitutions.
The log describes the job and forwards library diagnostics instead of reconstructing
an FFmpeg command. Invalid selections and unrecognized AVOptions fail explicitly.

`FFmpegWorker` owns all demuxer, decoder, filter, encoder and muxer contexts on
a background thread. It drains decoders, filter graphs and encoders at EOF,
rescales timestamps for each output stream, and reports progress numerically.
Library diagnostics are forwarded to the existing log signal. Pause uses a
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
and save PNG using QImage. Like the previous thumbnail call, this runs
synchronously. Seeking past the final frame uses the last decodable frame.

## Building and deployment

Use Qt 5.15 and FFmpeg 5.1 or newer. CMake discovers the six development libraries
through pkg-config; qmake uses pkg-config on Unix and `FFMPEG_ROOT` on Windows.
The shared libraries deployed with the application must match the build's ABI.
On Windows, include the FFmpeg DLLs **and their transitive dependencies** from
the same shared build. The installer template lists the six FFmpeg DLL families;
additional codec/runtime DLLs depend on the chosen distribution.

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

qmake and a fresh CMake configuration automatically detect this local installation.
To select another installation, set `FFMPEG_ROOT` in the environment or pass
`FFMPEG_ROOT=/path` to qmake / `-DFFMPEG_ROOT=/path` to CMake. Rerun the build
configuration and rebuild after changing libraries. An existing CMake cache can
be switched explicitly with `-DFFMPEG_ROOT="$PWD/builddir/nvenc-compat/install"`.

References: [NVIDIA legacy GPU support](https://nvidia.custhelp.com/app/answers/detail/a_id/3142),
[SDK 13.0 driver requirements](https://github.com/FFmpeg/nv-codec-headers/blob/n13.0.19.0/README).

The integration suite creates raw Y4M, WAV and SRT fixtures without CLI tools.
It checks decodeable output, frame counts, duration, metadata, stream selection,
external audio/subtitles, filtering, remuxing, standalone tracks, two-pass
statistics, metadata with spaces/quotes/Unicode, optional and repeated stream
selections, thumbnails, errors, input protection and pause/cancel/reuse. Tests
also exercise the application's Encoder/EncoderStream wrappers and, when
MKVToolNix is installed, the HDR metadata/remux chain. Optional codec cases are
skipped when that encoder is absent. GPU execution needs separate hardware tests.
Set `CINE_TEST_NVENC=1` when running the integration suite on an NVIDIA machine
to also exercise H.264, HEVC 8-bit and HEVC 10-bit/HDR through the application
encoder, including external audio and subtitles. These cases are opt-in because
they need access to a compatible GPU and driver.

API reference: [FFmpeg transcoding example](https://ffmpeg.org/doxygen/trunk/transcoding_8c-example.html).
