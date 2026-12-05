# Platform frontends

CMake selects the frontend from the target platform:

| Platform | Interface | Media backend |
| --- | --- | --- |
| Windows | WinUI 3 / C++/WinRT / XAML in `app/winui/`; `cmake/WindowsWinUI.cmake` | `cine::Queue` → `cine_media` |
| Linux | GTK3 C API in `app/gtk/` | `cine_media` directly |
| macOS | AppKit / Objective-C++ in `app/macos/`; `cmake/MacOSAppKit.cmake` | `cine::Queue` → `cine_media` |

`app/core/` is standard C++17 and FFmpeg. It contains value-owned jobs, a worker
with `std::thread`/condition variables, media inspection, HDR support, portable
encoding settings and the shared queue controller. All three frontends use the same
codec tables and settings-to-job translation. GTK retains its existing queue
and GLib settings persistence. There are no GUI headers in the shared core.

All desktop platforms build through the top-level CMake project. The interface
uses the system language for German, Dutch, Russian and Simplified Chinese,
with US English as the fallback.

## Windows and Linux encoding workspace

Both native frontends put **Media Browser** and **Preset Browser** on the left,
the **Queue** and source editor in the centre, and **Export Settings** on the
right. Drag the panel dividers to resize the workspace. **Window → Reset
Workspace** restores the default sizes. WinUI reduces the side panels as the
window narrows and allows workspace scrolling when it reaches its minimum layout.
Use **Window → Show Media and Preset Browsers** (`Ctrl+B`) to make
more room for the queue and preview.

Use **Window → Media Browser Address** (`Ctrl+Shift+L`) to reveal the browser
and select its current address. Type a folder path and press `Enter`, or use
the folder chooser. If the typed path cannot be opened, the previous folder
stays visible and the typed path
remains available for correction. Press `Esc` in the path field to restore
the open folder's address. Hover over the address to read it in full. The list
uses separate icons for folders, video files, audio files and other files.

With focus in the Media Browser list, use `Alt+Up` for the parent folder or
`F5` to refresh. The **Refresh folder** button also keeps selected items that
are still visible. Double-click or press `Enter` on a single folder to open it.
Press `Enter` on selected files or use **Add to Queue**. When the selection
includes multiple files, the button shows the file count. With a mixed
selection, `Enter` enqueues the files and keeps the current folder open.
Adding files is available while the queue is idle.
In WinUI, use **Show in File Explorer** from a file's context menu to reveal it
in its folder.

For folders with more than 1,000 visible items, the browser shows the first
1,000 in sorted order, with folders first. Use **…** to choose from all files
in the current folder.

Drop media files onto the queue or choose **Add files…** (`Ctrl+O`) to open the
native file picker.
If a selected file is already in the queue, the status bar reports the number
of skipped duplicates.

Use **Preset → Search Presets** (`Ctrl+Shift+P`) to reveal the preset browser
and focus its search field. The Preset Browser groups the shared codecs under
**Web Video**, **Hardware Encoding**, **Broadcast & Production** and
**Stream Copy**, alongside saved **User Presets**. XAVC 4:2:2 belongs to
**Broadcast & Production**. Choose **Source** in **Stream Copy** to copy video
without re-encoding.
Choose **WAV PCM 16-bit**, **FLAC Lossless**, or **AAC 192 kbps** under **Audio Only**
to export selected audio tracks without video or subtitles. WAV and FLAC accept one audio track per source.
Press `Ctrl+S` to save the current export settings as a user preset.
Press `Enter` in the search field to apply a single available result.
Press `Down` in the search field to move to matching results.
Search matches preset names, encoder names and group names, including **User Presets**.
Combine terms, such as `web x265 10 bit`, to narrow the results. Press `Esc` in
the search field or results list to clear it. Clearing the query
restores the previous group expansion and keeps the group of a newly applied
preset expanded. Preset tooltips show the full name and,
when applicable, explain why the preset is unavailable. Selecting a
preset leaf applies it immediately in both frontends; **Apply Preset** also
reapplies the selection. **Delete** is available for selected user presets when
the queue is idle. System presets
reset encoding controls to their defaults and select the codec, retaining the
current output folder. User presets load all saved XML settings. **Export
Settings** shows the output container and the applied preset or **Custom
settings**, including while the preset browser is filtered. In video stream
copy mode, the panel explains how to enable quality and resize controls.
Use **Preset → Show Applied Preset** (`Ctrl+Shift+A`) to reveal the currently
applied preset in the list.
Press `Ctrl+E` to focus the export settings sections.

Queue rows show each source, proposed output path and job status. Open the
row's context menu to edit source tracks or the source range, focus
**Export Settings**, or remove the source. Press
`Delete` while the queue has focus to remove the selected row.
`Ctrl+Up` and `Ctrl+Down` move it while keeping it selected. **Open source
folder** and **Copy source path** are available in both frontends. For
same-named sources, queue rows show distinguishing folder names. WinUI
can highlight a completed output in File Explorer. GTK opens the output's
containing folder.
In either frontend, **Open output file** launches an export in the system's
default application. If the export could not be saved to its destination,
the row labels the encoded file **Kept** and the command opens that file.
**Copy output path**
copies the path to the same file, including when the queue uses a unique filename.
**Review failures** selects the first failed job and opens its diagnostic in
the log. To review a different job, use **View queue log** in its context menu.
Use `Ctrl+J` to open the latest log entries from any pane.
Use `Ctrl+1` to return focus to the encoding queue.
**Edit → Select Unreadable Source** selects the first unreadable item and opens
its **Source** tab so you can review the inspection error before removing it.
**Edit → Select Failed Job** finds the first job with an encoding or save error.
The queue context menu opens **Rate control settings**, **Size & filters
settings** and **Audio & subtitles settings** directly. To use
**Two passes**, choose **Average bitrate** with a supported software encoder
and enable a video track for each job.
The queue heading counts completed, failed and cancelled jobs as they occur.
**Edit → Clear Queue…** asks for confirmation before removing the jobs and
their per-file settings. **Output folder** sits below the queue. Use `Ctrl+L`
to open the folder picker. The clear button and **File → Use Source Folders**
restore export beside each source. Press Enter to apply a typed path
and check its availability. Starting with an invalid path selects it in the field
so you can replace it or use **Browse…**. The queue reserves a unique filename at startup when
a destination already exists.

**Start queue**, **Pause / Resume** and **Stop** share the queue toolbar.
Use `Ctrl+Enter` to start a ready queue.
When the queue cannot start, a message above the job list explains why and
names the affected source when applicable. **Edit tracks** opens the source
that needs a track selection. **Edit range** opens the source with an invalid
range and selects its **Out** value for replacement. **Review source** opens the
inspection details for an unreadable file. **Edit crop** opens **Crop & trim**
when the queue's crop would remove an entire frame.

During encoding, the status bar shows progress, estimated time remaining and the
average speed for the current pass, expressed as a multiple of real-time playback,
alongside the current job's position in the queue. **Queue → Go to Active Job**
selects that job and moves keyboard focus to its row.
Paused time is excluded from speed and ETA. In a two-pass job the percentage
covers both passes, while the ETA covers the current pass.

Export Settings applies to all unfinished jobs at startup. The **Source** tab
contains track selection and external audio/subtitles. It shows the selected
filename and lets you copy its full path from the toolbar. External tracks show
their source filename. Tracks excluded by the audio or subtitle export
settings are marked **Off in export**. The summary counts the tracks included
in the export and links to **Audio & subtitles settings** when those settings
exclude all selected tracks or the container rejects the subtitle codec.
For SRT in MP4, choose **MP4 timed text** when that encoder is available.
**Source Range** contains per-file
In/Out controls.
A queue row shows the selected range duration and offers the exact endpoints
on hover. When Out is at or before In, the queue names the file to correct
and disables Start until its range is fixed or turned off. Start also requires
at least one output track per unfinished job. Track selection and the export
settings for audio and subtitles both affect this check. The **Preview** tab
shows the selected source and offers **Retry preview** after a playback error.
**Log** retains diagnostic details.

## Windows interface

The native WinUI window provides:

- File picker, command-line files and drag/drop; background media inspection;
  queue removal and ordering.
- A single embedded `MediaPlayerElement` connected to a `MediaPlayer` in the
  Encoding tab. Play/pause, mute,
  timeline seeking, time entry and frame-rate-based stepping operate on this
  player. Rapid seeks keep the latest requested position; replay rewinds at EOF.
- Per-file start/end markers, an exclusive end boundary and an optional range
  override. Playback remains on the whole source, and no PNG frames are created.
- Video/audio/subtitle selection, external audio/subtitles, language/title/default
  disposition editing and opening the source folder.
- The shared codec presets and encoding controls: rate control, two passes,
  cropping, resizing, filters, audio/subtitles, color/HDR, metadata and AVOptions.
- Named presets, output folder selection, progress/logging, pause/resume/cancel,
  and confirmation before stopping an active encode when closing the window.

`cine::Queue` inspects inputs on a separate thread. Its public editing methods
and `poll()` run on the UI thread; worker callbacks only update synchronized
state. Completed entries are skipped on a later start. Outputs are encoded in a
private directory beside their destination and published without overwriting
an existing file. A failed publication retains the completed file and reports
its path in the log and queue tooltip. Pause and cancellation also cover both
passes. Per-file trim ranges override the queue's default start/duration.

WinUI uses Windows MediaPlayer for preview and can retry playback with an
FFmpeg-backed preview stream. Windows N editions need their media components installed.
A preview failure is shown inline and does not block encoding or time entry.
Preview displays the source; output crop, resize and color filters are applied
only during encoding. Frame steps based on FPS are approximate for VFR media;
stream-copy output cuts are limited by keyframes.

User presets can be imported and exported from the Preset Browser. Preferences
and presets from the former Qt application are not migrated automatically.

Build with `tools/build-winui.ps1` on Windows using Visual Studio 2019 **16.11**
and **v142** (the defaults). C++20 coroutines require that VS servicing branch.
The CMake target invokes the C++/WinRT MSBuild project with the same toolset and
Windows SDK as the backend, and restores pinned NuGet packages. Build directories
include the VS version, toolset and architecture. The minimum target is Windows
10 1809 / build 17763. The x64 CI workflow builds both FFmpeg and the application
with v142 hosted in VS 2022 and runs tests on Windows; the actual VS 2019
IDE/MSBuild installation needs local validation. ARM64 is also configured in the
project but has no CI runner here.
Distribute all output resources and DLLs, plus install the matching Visual C++
Redistributable. The Windows App SDK runtime is deployed beside the executable.
See [Microsoft's self-contained deployment guidance](https://learn.microsoft.com/en-us/windows/apps/package-and-deploy/self-contained-deploy/deploy-self-contained-apps).

## macOS interface

The AppKit workspace includes media import, a job queue, presets and export
settings. Inspect source tracks and set a trim range before starting a job.
Use the encoding log to review progress and errors. The app bundle targets
macOS 12 Monterey and later. See the [build guide](build.rst) for dependencies.

## Linux interface

- Add multiple local files through the native chooser, command line, desktop
  launcher or drag and drop. Inspection runs off the UI thread.
- Queue and reorder files, select video/audio/subtitle tracks, add external tracks, edit
  their language/title/default disposition, and open the source in a player.
- Preview the selected source in Encoding. Playback controls in Encoding and
  Source Range share the same playhead.
- Select the existing 31 codec variants, stream copy, containers, rate control,
  resizing, frame interpolation, temporal trimming, spatial cropping,
  video/audio filters and advanced encoder options.
- Save/load named presets; encode audio/subtitle tracks separately by selecting
  only those tracks and choosing a suitable container.
- Run single or two-pass encoding, see numerical progress and a bounded log,
  pause/resume, cancel, and close safely while encoding.

Settings apply to all unfinished entries when **Start queue** is pressed.
Track selections and enabled **Source Range** ranges are per file.
Completed entries stay in the queue and are
skipped on subsequent starts; remove and add a source again to re-encode it.
Unavailable encoders produce explicit errors; hardware availability also depends
on the GPU and driver. Select a subtitle encoder compatible with the destination
container, for example MP4 timed text for MP4.

### Where to find the editing controls

| Task | GTK control |
| --- | --- |
| Choose a clip | Select a queue row, then open **Source Range** |
| Play the source | **Play / Pause**, **Stop**, **Mute / Unmute** in Encoding or Source Range |
| Scrub and select boundaries | Timeline, **Previous frame / Next frame**, **Set start / Set end** |
| Enter exact timestamps | **Position**, **Start**, **End** accept `HH:MM:SS.mmm`, `MM:SS.mmm` or seconds |
| Enable / remove a per-file range | **Use range for this file** / **Reset** in Source Range |
| Crop edges | **Export Settings → Crop & trim**, left/right/top/bottom in pixels |
| Apply a default trim to the queue | **Crop & trim → Queue default start / duration**; an enabled per-file range takes precedence |
| Limit to shorter external audio/video | **Crop & trim → Limit duration to the shortest selected audio/video source** |
| Resize / change frame rate | **Size & filters**: resolution presets, dimensions, SAR 1:1, FPS, simple/interpolated/MCI/blend conversion |
| Rate limits / passes | **Rate control**: CRF/CQ, ABR, CBR, VBR, CQP, min/max bitrate, buffer, software two passes or NVENC multipass |
| Profile / level / pixel format | **Video** (empty overrides use the selected codec variant) |
| Color | **Color**: primaries, transfer, matrix, range tag; separate conversion checkboxes use zscale |
| HDR mastering | **HDR mastering**: Display P3/DCI-P3/BT.2020/BT.709, min/max luminance, MaxCLL/MaxFALL, custom coordinates |
| Descriptive metadata | **Metadata**: title, author/artist, performer, year/date, description, source tags and chapters |

The end boundary is exclusive. A range must have its end after its start.
GStreamer decodes video and audio in the background, synchronizes playback and
performs accurate asynchronous seeks. Rapid seeking keeps the latest requested
position. The video sink sends QoS feedback and drops late frames, allowing
heavy video to catch up without starving audio. Audio-clock loss and latency
changes are handled without resuming a user-paused preview.
Frame steps pause playback and use the source frame rate (an estimate
for variable-frame-rate sources). Loading a source starts paused; playback
pauses when changing files or starting encoding. Stop rewinds to the beginning.
At the end of the source, Play restarts playback. Trim markers use the current
source position; playback is not restricted to the marked range.
The preview shows the source frame; crop/resize/color settings apply to the output.
Stream-copy cuts are limited by keyframes; choose a video encoder for precise
cuts. Trim timestamps also apply to external tracks, keeping their source
timelines aligned. The shortest-source option uses known source durations and
does not count subtitle files. Cropping happens before resizing.

Both desktop frontends use non-editable lists for profile, level, pixel format,
speed preset and all rate-control numbers (quality/QP, target and minimum/maximum
bitrate, and buffer size). Choices update immediately when the video codec,
pixel format or rate-control mode changes. Quality ranges and integer/fractional
precision follow the encoder. Bitrate and buffer lists offer common values and
retain compatible numeric values from saved presets. CBR uses the target bitrate
for both rate limits; QP disables bitrate controls. Pixel formats and hardware
speed presets reflect the installed FFmpeg build; QSV/VAAPI upload formats are
selected automatically.
Codec variants are checked against the installed encoder's pixel formats,
including their default bit depth. Unsupported variants are disabled in the
codec list and shown as unavailable in system presets. Loading an unavailable saved
selection shows its reason and retains the requested settings until the user
chooses a supported variant; the application never silently reduces bit depth.
The shared job preflight rejects unsupported pixel formats before output files
or private encoding directories are created.
Incompatible saved overrides fall back to a compatible value when displayed,
and unsupported controls are disabled. Metadata, filters and advanced AVOptions
retain text input. Software two-pass mode requires ABR and H.264, H.265 or VP9;
NVENC multipass is a separate encoder option. Color conversion requires a build
of FFmpeg with zscale and usable source color tags. Without the conversion
checkbox, a color selection changes the output tag only. The range selector
also changes a tag; use a video filter for range conversion. HDR mastering
fields are written natively to MKV/MP4/MOV and supplied to encoders that support
them; they do not perform HDR tone mapping. In stream-copy mode, only container
HDR fields change, while existing bitstream SEI remains untouched.
All encoding controls are saved with GTK presets, including queue trim defaults;
per-file ranges belong to the current queue and are not stored in presets.

Outputs use `<source>_encoded.<extension>` and a numbered suffix when necessary.
Encoding and pass statistics use a private temporary directory next to the final
output. Only successful jobs are published, without overwriting existing files.
Failed/cancelled jobs remove their temporary output; if publishing a completed
file fails, the log and Output column identify the retained file for recovery.

The GTK frontend uses the system GTK theme and native file dialogs. Workspace
backgrounds, text, selection and accents follow the active theme; light/dark
theme changes apply to the open window without restarting. The application
does not force a dark preference. GTK chooses the Wayland/X11 backend.
Below 1100 logical pixels, or if the Queue toolbar cannot fit on one row, the
workspace shows one full-width page at a time:
Queue, Media and presets, or Export settings. The compact toolbar switches
pages and keeps the queue controls visible. Narrowing the window keeps the
focused panel in view; widening it restores the side-by-side panes.
All widgets are accessed from the GLib main loop; encoding
callbacks only update synchronized data consumed by a timer.
The compact client-side titlebar uses the system GTK theme for its window
buttons, including their sizes and hover/pressed states, and follows the
desktop's configured button layout. GTK retains window dragging, edge resizing,
double-click titlebar actions and the window menu on both backends. Closing
through the titlebar uses the same encoding-stop confirmation as the File menu
and window manager.

Encoding, preview, media-inspection and settings-validation errors appear in a
closable error banner below the lower panel, visible on every editing tab.
The same message remains in Log. The banner follows the system GTK error colors;
long messages wrap and scroll within a bounded height.

## Configuration and migration

GTK keeps application settings in a UTF-8 GLib key file and named encoding
presets in XML:

- `$XDG_CONFIG_HOME/cine-encoder/gtk-settings.ini`
- `$XDG_CONFIG_HOME/cine-encoder/gtk-presets.xml`

With no `XDG_CONFIG_HOME`, GLib uses `~/.config`.

WinUI stores encoding settings and named presets as UTF-8 XML:

- `%LOCALAPPDATA%\CineEncoder\WinUI\settings.xml`
- `%LOCALAPPDATA%\CineEncoder\WinUI\presets\<name>.xml`

Both frontends use the same XML format (`cine-encoder-presets`, version `1`),
with named `preset` elements containing `setting` elements keyed by their `name`
attribute. All encoding fields are retained, including Unicode metadata,
multiline encoder options and HDR settings. TinyXML2 11.0.0 is bundled under
`app/third_party/tinyxml2`; no additional dependency installation is needed.

Encoding presets use only `.xml`; earlier text/INI preset formats are not loaded
or migrated automatically.

Preset loading validates values before replacing settings. Saving publishes a
complete temporary file atomically. Per-file ranges belong to the current queue,
not saved presets. Old Qt QSettings and binary preset data are left intact.

The new GTK interface is not a pixel-for-pixel reproduction of the old Qt UI.
GTK uses GStreamer playbin with a bounded appsink queue and GTK drawing surfaces
that preserve the display aspect ratio. Frames remain in memory; seeking never
creates PNG files. Install the GStreamer base plugins and codec plugins for the
formats you use (usually good/bad/ugly and libav). Preview errors appear in the
preview area and log without preventing FFmpeg encoding. Both frontends
use the same native HDR metadata implementation in `app/core/hdr.cpp`.
MKVToolNix is no longer needed; neither frontend invokes `mkvpropedit`.
Source color properties and copy-mode stream metadata are preserved by the
shared backend. Container metadata is independent of the selected encoder;
HDR signaling inside the compressed bitstream depends on codec/driver support.

## Verification

```sh
cmake -S . -B builddir/gtk -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build builddir/gtk --parallel
ctest --test-dir builddir/gtk --output-on-failure
```

`media_integration` generates local fixtures and verifies encoding, decoding,
filters, trimming, external tracks, remuxing, metadata, Unicode, two passes,
thumbnails, error diagnostics, input/hardlink protection and pause/cancel/reuse.
`gtk_presets` runs the GTK software codec presets and verifies saved options
against encoded outputs: rate controls, crop, four frame-rate conversion modes,
color conversion, decoded HDR mastering metadata and timecode parsing.
`linux_without_qt` checks the executable's transitive
shared libraries with ldd.
`hdr_integration` verifies native MKV HDR edits with unchanged compressed packets,
MP4/MKV round trips, source preservation, and single/two-pass HEVC HDR SEI.
`playback` tests real video and audio decoding, pause/resume, rapid accurate
seeks, end-of-stream/replay, Unicode paths, switching sources, audio-only input,
error recovery, sustained audio with slow video conversion, audio-clock recovery
and resource cleanup using a fake audio sink; no display is needed.
`gtk_frontend` exercises folder navigation, adding media through the Media Browser,
searching/applying XML presets, inspection, shared preview controls and moving frames,
per-file range selection/reset, frame steps, asynchronous seeking, cropped and trimmed two-pass batch outputs, pause/resume,
cancellation, cleanup and existing-output protection.
It needs a GTK display and libx264, and is skipped without a display. In headless
CI, run it with `xvfb-run -a ctest --test-dir builddir/gtk --output-on-failure`.
Use `G_DEBUG=fatal-criticals` to make GTK API errors fatal.
Set `CINE_WINUI_SCREENSHOT` to an absolute PNG path when running the WinUI
application with `--smoke-test` to render the actual workspace for visual review.
The same run captures the compact layout, a narrow error banner, Media Browser
icons in both themes and the Export Settings tab grid at several widths. Pass a
video file to capture Source and Source Range with active controls.
Set `CINE_WINUI_CHECK_FALLBACK=1` with a source that needs FFmpeg preview to
exercise playback and seeking. Set it to `unavailable` with a source that can
be inspected but cannot be played on the test machine to verify that the
queue stays available.

Set `CINE_WINUI_CHECK_BATCH=1` and pass two or more disposable media files to
`--smoke-test` to verify Start queue, Pause/Resume, progress and published output
through the WinUI window. This encodes into the inputs' folders using the default
settings. Use `CINE_WINUI_CHECK_BATCH=failure` with disposable video inputs to
exercise the error banner and log action with an invalid encoder option. Use
`CINE_WINUI_CHECK_BATCH=external` with audio in the second input to verify its
external track label on the first job before encoding. Set
`CINE_WINUI_CHECK_INTERACTION=1` for a smoke session that remains
open for manual checks. Smoke runs skip loading and saving user preferences. The Linux GTK workflow
builds both the application and tests, runs them under Xvfb, and uploads workspace
renders and test diagnostics.

`xml_presets` verifies XML round trips, Unicode metadata, escaping, multiline
options, named presets, atomic replacement and rejection of invalid XML/settings.

`desktop_queue` exercises the controller used by WinUI on both operating systems:
preset round trips (including Unicode and newlines), invalid settings, asynchronous
inspection, deduplication/reordering, per-file trim and crop, two-pass encoding,
pause/cancel, external audio, shortest-source duration and safe publication,
including a destination created by another process during encoding.

On Windows, CTest runs `winui_startup` and `winui_queue_smoke` in a desktop
session. The queue test generates its own media in the build directory and
checks Source and Source Range, FFmpeg preview and seeking, completion, pause
and resume, failure review, stopping a batch, recovery from an unreadable file
and external audio. The Windows system player still needs release checks with
representative formats for audio, scrubbing, replay, source switching and trim
markers. Native
WinUI compilation and execution cannot be validated by a Linux build.
