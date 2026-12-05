# Cine Encoder for Android

A native Android video studio built with Kotlin, Jetpack Compose and AndroidX
Media3. Application code remains **GPL-3.0-or-later**, like the desktop project.
Android is an independent Gradle project; desktop CMake builds are unchanged.

## Version 1.0.0

- Android 10 / API 29 and later. Russian and English interfaces, selected by the
  device language. Dark ink surfaces, mint accents and native Compose controls.
- Import multiple videos through the system document picker, or share videos
  from another app to Cine Encoder. No broad photo/storage permissions.
- Four presets: Everyday, Small & shareable, Keep the detail, Choose a size.
- Original, 1080p and 720p resolution limits without intentional upscaling;
  optional audio removal. Portrait and landscape aspect ratios are retained.
- On-device export to MP4, Matroska/MKV, QuickTime/MOV, WebM, AVI, MPEG-TS and
  MPEG-PS. Separate video/audio codec selectors show compatible combinations.
- H.264, HEVC (8/10 bit), VP9, AV1, MPEG-2, ProRes Proxy/LT/422/HQ,
  DNxHR LB/SQ/HQ/HQX, Motion JPEG and video stream copy.
- AAC, Opus, Vorbis, MP3, AC-3, MP2, FLAC, ALAC, PCM 16-bit and audio stream copy,
  according to the selected container. Only the first video/audio tracks are used.
- Automatic processing uses the system codecs for MP4/H.264 or HEVC with AAC;
  other combinations use bundled FFmpeg. Automatic mode retries through FFmpeg
  if the system cannot process the source. Explicit System mode fails rather than
  silently substituting another codec; Software mode always uses FFmpeg.
- Foreground service, progress notification, cancellation and per-video retry.
  Android's background execution time limits still apply.
- Pending gallery entries remain hidden until the file is copied successfully.
  Finished videos are published in `Movies/Cine Encoder`, with playback/sharing
  using their actual container MIME type. Gallery/player compatibility depends
  on the installed apps; editing formats can be opened on a desktop instead.
  Original videos are never overwritten or deleted.
- Queue/settings/history are stored atomically in app-private storage. An export
  interrupted by process death becomes a retryable error, rather than silently
  restarting. Restarting a job begins it from the start.
- The application declares **no Internet permission**. No account, advertising,
  analytics, billing or server upload is included in this development release.

Extended formats use FFmpeg 8.1.2 GPL binaries from JavaCPP Presets 1.5.14, pinned
in Gradle, for **arm64-v8a and x86_64**. No JavaCPP runtime is used. At startup,
the app reads the actual encoder/muxer list; unavailable options are disabled.
On 32-bit devices the app retains system MP4 export, without the extra FFmpeg
formats. Native programs execute from the extracted, installed native library
directory, with their matching shared libraries. They are never downloaded or
executed from a writable app-data directory.

Regular document descriptors are passed through redirected stdin to FFmpeg;
the child opens `/proc/self/fd/0` to retain seeking. Bounded or non-seekable
provider documents are copied to app-private temporary storage and cleaned up
afterward. The same fallback handles providers that prohibit procfs reopening
of a granted descriptor. FFprobe also inspects formats Android cannot inspect.
The picker accepts video MIME types, MXF and generic binary documents; import
still validates that the selected file actually contains a readable video track.

Target-size mode calculates a bitrate budget with room for audio/container
overhead. **It is an estimate, not a strict file-size guarantee.** Device codec
rate control can change the final size. Unsupported inputs and
insufficient storage are reported per video. A smaller file is not guaranteed
for an input that is already efficiently compressed.

Re-encoded HDR is tone-mapped to SDR. ProRes and DNxHR use profile-driven quality
and do not advertise a target size; their output can be much larger than the
source. MPEG-2 uses the nearest supported standard frame rate. Stream-copy mode
does not scale or re-encode video; its source streams must fit the selected
container. Selecting audio Copy retains the first compressed audio track.

This release does not promise desktop HDR mastering edits, Dolby Vision
preservation, multiple audio/subtitle tracks, chapter transfer, two-pass encoding,
MXF/broadcast compliance or frame-accurate trim. The existing Android queue/UI
and the desktop's codec/profile conventions are retained, with a second FFmpeg
engine for formats the system engine cannot export.

Some providers grant only temporary access when sharing a video. If a queued
source becomes unavailable after restarting the app, select it again using the
document picker. Deleting or moving gallery outputs outside the app leaves a
history entry; opening it reports that the file is unavailable.

## Build

Open this `android` directory in Android Studio, using JDK 17. The pinned build
uses AGP 8.10.1, Gradle 8.11.1, Kotlin 2.1.20, Compose BOM 2025.05.01 and Media3
1.6.1. Install Android SDK Platform 36 and Build Tools 35.0.0. Set `ANDROID_HOME`
or create `local.properties` with `sdk.dir=/absolute/path/to/Android/Sdk`.

```sh
./gradlew assembleDebug testDebugUnitTest lintDebug
# Windows:
.\gradlew.bat assembleDebug testDebugUnitTest lintDebug
```

From the repository root on Windows, an optional local tool bootstrap downloads
JDK 17, Gradle and the Android SDK into ignored `builddir/android-tools`. Review
the Android SDK license prompt when installing:

```powershell
powershell -ExecutionPolicy Bypass -File tools/bootstrap-android.ps1
powershell -ExecutionPolicy Bypass -File tools/build-android.ps1
```

The debug APK is `app/build/outputs/apk/debug/app-debug.apk`. It is signed with a
development key, not a Play Store release key. Install using Android Studio or:

```sh
adb install -r app/build/outputs/apk/debug/app-debug.apk
```

The repository's `tools/build-android.ps1` also copies the APK to
`builddir/installers/CineEncoder-Android-debug.apk` for convenient installation.

`testDebugUnitTest` covers bitrate budgeting, container/codec compatibility,
stream-copy restrictions, old-queue migration, native ELF dependency closure,
16 KB alignment and Compose interactions. The same pinned FFmpeg distribution
for the host OS performs real exports across all seven containers and editing
codecs, then probes and decodes them. A packet hash verifies video stream copy.
Robolectric renders the studio, queue and format settings into
`app/build/screenshots`. Host tests do **not** validate Android process/descriptor
handling, MediaCodec exports or foreground service behavior on physical devices.

Before release, test representative H.264/HEVC/HDR phone recordings on physical
devices: export, background/locked-screen operation, cancellation while encoding
and saving, low storage, denied notifications and process-death recovery. Check
that outputs play with the expected duration, orientation and audio.

## Licensing

The root `LICENSE` and third-party notices are included in the APK. The combined
application remains GPL-3.0-or-later. AndroidX, Kotlin and kotlinx.coroutines use
Apache-2.0. The GPL-enabled FFmpeg distribution includes x264 and x265; the pinned
artifacts and upstream source/build recipe links are recorded in
`app/src/main/assets/FFMPEG-BUILD.txt` and `THIRD_PARTY_NOTICES.txt`. Distribute the
exact corresponding application/dependency sources, build instructions and
third-party notices with releases under the applicable licenses. The desktop
project's license is unchanged.

Run `powershell -NoProfile -ExecutionPolicy Bypass -File tools/package-android-source.ps1`
from the same checkout used to build the AAB. The resulting ZIP contains the
application sources and build scripts. It does not include the source of the
prebuilt native libraries. See [native source audit](native-source-audit.md)
before distributing the release.

## Signed release for Google Play

Use your Google Play upload key. For a first release, create a dedicated
keystore with JDK `keytool -genkeypair -keystore <path> -alias cine-upload -keyalg RSA -keysize 2048 -validity 10000`.
Keep the keystore and its backup outside the repository.

In the build process environment, set `CINE_ANDROID_KEYSTORE` to the keystore
path, `CINE_ANDROID_KEY_ALIAS` to the key alias, and
`CINE_ANDROID_STORE_PASSWORD` and `CINE_ANDROID_KEY_PASSWORD` to their respective
passwords. For a PKCS12 keystore created by the command above, use the same
password for both. Supply passwords through your local secret manager or CI
secrets and clear them from the shell environment after the build.

From the repository root, run `powershell -NoProfile -ExecutionPolicy Bypass -File tools/build-android.ps1 -Release`.
The signed bundle is staged at `builddir/installers/CineEncoder-Android-release.aab`.
Use this key for uploads and configure Play App Signing in Play Console.
