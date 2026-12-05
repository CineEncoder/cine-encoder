# Android native source audit

The Android package embeds the GPL build of FFmpeg 8.1.2 from JavaCPP Presets
1.5.14 for arm64-v8a and x86_64. The Android binaries were checked directly for
their embedded FFmpeg configuration. Both have `--enable-gpl` and
`--enable-version3`.

The configuration enables these external libraries in both ABIs:

- x264, x265, OpenH264, libvpx, libaom, SVT-AV1 and libwebp
- LAME, Speex, Opus, OpenCORE AMR-NB/AMR-WB and VisualOn AMR-WB encoder
- OpenSSL, SRT, libxml2, FreeType, HarfBuzz, zlib and zimg

Start with the [upstream recipe and patches](https://github.com/bytedeco/javacpp-presets/tree/1.5.14/ffmpeg).
Verify linked and bundled components against both binaries, including static
and transitive dependencies. Preserve the exact source revisions, patches,
build scripts and applicable license and copyright notices. The recipe fetches
x264 from the moving `stable` branch. The recipe alone cannot establish which
x264 revision was used. Obtain release build provenance or replace the prebuilt
artifacts with a build made from recorded source revisions and checksums.

Pair the application source ZIP with the verified native source package for the
same AAB. Record the AAB and source archive hashes, and provide a clear download
link with the distribution at no additional charge, as described in
[GPLv3 section 6](https://www.gnu.org/licenses/gpl-3.0.html#section6).

Status: application source archive can be prepared now. Exact native source
provenance and the complete third-party notices are pending. The upstream links
in the app assets document the current build and are not a complete source kit.
