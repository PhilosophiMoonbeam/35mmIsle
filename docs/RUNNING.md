# Running the native application

Prebuilt preview Runtime archives do not require development SDKs or build tools. Host graphics, audio and input support remain required. Developers should first prepare the dependencies in [Building the native runtime and tools](BUILDING.md). Run build commands from the repository root; run installed commands from the extracted directory containing `bin/`.

[Project README](../README.md) · [Admission index](development/ADMISSION.md)

- [Prebuilt Runtime](#prebuilt-runtime)
- [Native application](#native-application)
- [Graphics devices (current source)](#graphics-devices-current-source)
- [Window and fullscreen controls](#window-and-fullscreen-controls)
- [Opt-in diagnostic labels](#opt-in-diagnostic-labels)
- [Terminal evidence](#terminal-evidence)
- [Native Snap Station](#native-snap-station)

## Application usage

### Prebuilt Runtime

Download the corrected Windows x64 Runtime ZIP or Linux x64 Runtime TAR.GZ from
[preview 9](https://github.com/PhilosophiMoonbeam/35mmIsle/releases/tag/v0.1.0-preview.9).
GitHub's automatic source-code archives are not executables. Extract the
**whole Runtime package**, including `bin/`, libraries, shaders and notices;
do not copy only the executable.

The application reads your own supported **US Pokémon Snap** ROM. It detects
z64/v64/n64 byte order from content and never modifies or bundles the ROM.
Open a terminal in the extracted directory containing `bin/`.

Windows PowerShell:

```powershell
.\bin\35mmisle.exe "C:\path\pokemonsnap.z64" --diagnostics
```

Linux:

```sh
./bin/35mmisle "/path/to/pokemonsnap.z64" --diagnostics
```

Replace the ROM path. Existing default application data is reused; select a
different data root with `--data-directory` only when intended. No configuration
or JSON editing is needed. `--diagnostics` is optional and does not automate play.
See [controls](#native-application) and [diagnostic reporting](#opt-in-diagnostic-labels).
The [GPU selection and renderer reporting](#graphics-devices-current-source)
and [window and fullscreen controls](#window-and-fullscreen-controls) below
are newer than these unchanged preview 9 archives. Use a current source build
or a Runtime packaged from that source for those features.

The LUS frontend needs working OpenGL support; canonical game rendering needs
a Vulkan loader and compatible device/driver. Linux also requires compatible
glibc/libstdc++ and display/audio/device backend libraries; it is not a
universally static package. Native hosted Windows build/package checks do not
establish Windows 11 gameplay or physical-device qualification.

### Native application

With the host dependencies above and `LLVM_ROOT` pointing to the sealed LLVM root prepared in BUILDING, build the actual application and all required native services:

```sh
cmake -S . -B build/native-game -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DISLE_BUILD_HOST_PROBE=ON -DISLE_BUILD_AUDIO_PROBE=ON \
  -DISLE_BUILD_GAME_ENGINE=ON -DISLE_BUILD_RSP_PROBE=ON -DISLE_BUILD_RDP_PROBE=ON \
  -DCMAKE_PREFIX_PATH="$PREFIX" -DISLE_LLVM_ROOT="$LLVM_ROOT"
cmake --build build/native-game --target 35mmisle --parallel 2
build/native-game/35mmisle /private/pokemonsnap.z64
```

The Windows full-host preset builds `build/windows-host-release/Release/35mmisle.exe`. The application requires compatible Vulkan and SDL3/OpenGL support; it reads the exact supported ROM without modifying or bundling it. `--data-directory` selects profile/configuration storage. `--cpu-renderer` requires an actual Vulkan CPU device; it is not a null backend. `--disable-input` disables controller acquisition only, not Audio or graphics.

Canonical Save slots live in `<data-directory>/profile`; pass the data root,
not that `profile` subdirectory. Diagnostic text reports live in the data root.

Preview 9 uses SDL's system-default playback device and follows default-device
changes. Preview 8 instead selected the first enumerated endpoint, which could
send sound to monitor speakers. This routing correction does not establish
Original audio fidelity or physical-device qualification.

`--renderer-resources PATH` selects the existing pinned LUS shader-resource directory explicitly; for the build above, use `build/native-game/host-renderer-resources`. An explicit path must contain `shaders/opengl/default.shader.glsl`; a missing path fails rather than falling back. Omit the option to retain installed-resource discovery and the build-tree default. This selects renderer support data, not ROM assets or an alternative graphics backend.

The product's persistent `game_owner::Owner` constructs and retires State, Runtime, Manager, native continuations, Input, GTL and canonical graphics on a dedicated GAME thread. Main continues actual events and platform requests while Source is inside native waits. Completed pixels remain borrowed until main copies or explicitly declines them; only GAME then releases the real FrameToken.

Native reset preserves the same GAME thread, Input Service and Snap Station. The old Runtime, profile lock, queued acquisitions and native borrowers retire before ordinary boot reopens the profile under the next application epoch. F9/reset decisions are consumed outside returning Source/native callbacks; main never selects a Source scene or advances OM.

Default keyboard controls:

|Keyboard|N64 control|
|---|---|
|`W` / `A` / `S` / `D`|Analog stick: up / left / down / right|
|`X`|A: confirm; shutter while Z is held|
|`C`|B: cancel|
|`Z`|Hold Z: camera viewfinder|
|`Space`|Start: Title menu; course pause|

Earlier downloaded Linux products exercised these bindings through ordinary SDL keyboard input. Preview 9's narrow smoke covers Title, F9 feedback and normal closure; gamepad/device qualification remains separate.

**F9 is optional Snap Station printing**, not a camera/course control. Without
`--snap-station-directory`, it only reports “no output directory configured” in
the window title; it does not connect a printer or request application exit.

Current candidate-specific execution evidence is in [Runtime status](STATUS.md#runtime-status) and [ADMISSION](development/ADMISSION.md); earlier campaign, numerical, photo and menu proofs do not transfer automatically to a changed executable. Preview 9 pins `b701ece`, passes all ten native hosted jobs and preserves preview 8's original assets with a public defect notice. Its production RSP backend remains source-backed LLVM 21.1.8 and the selected MIT parallel-rsp helpers. CI requires explicit [candidate retention authorization](BUILDING.md#preview8-candidate-retention) for exact-byte inspection and smoke; release publication is separate. The maintainer's clean-room Snap distribution basis is recorded in [LICENSING](planning/LICENSING.md#preview8-maintainer-disposition); actual third-party notices still apply. No ROM, extracted assets, private profiles/captures or SDK is bundled. Hosted MSVC `/MT` packaging is not Windows 11 gameplay, hardware, full-campaign or fidelity qualification.

### Graphics devices (current source)

Canonical Vulkan renders the game; SDL3/LUS OpenGL presents it in the window.
They can use different devices. Add `--diagnostics` and check the Vulkan
device/driver and the actual OpenGL renderer in `last-diagnostic.txt` after
normal close. An unknown or ambiguous comparison does not establish that the
devices match. A selection or offload hint is not proof of a rendered frame.

#### Linux

The packaged SDL3 build uses X11, including through XWayland when it provides
a usable X11/OpenGL session; it does not include a native Wayland backend.
Start directly from a local graphical session. The same launch policy applies
to the source executable built against that SDL setup and to the relocatable
Runtime. For an archive made from current source, extract the whole package
and run the installed binary, not a copy of `bin/35mmisle` on its own:

```sh
# From the source tree after building the application
build/native-game/35mmisle "/path/to/Pokemon Snap.z64" --diagnostics

# From the extracted Runtime directory
./bin/35mmisle "/path/to/Pokemon Snap.z64" --diagnostics
```

On a cooperating Mesa stack, an ordinary launch can request a compatible
discrete GPU with an unambiguous PCI address for both renderers. This is a
per-process preference, not a change to the desktop's power settings or
display/scanout device. The application leaves inherited Mesa, NVIDIA,
software, loader and explicit display-backend choices in place. To keep an
intentional Mesa choice, specify it for this launch; replace the sample PCI
address with the one for the GPU you intend to use (including a low-power GPU):

```sh
DRI_PRIME=pci-0000_02_00_0 ./bin/35mmisle "/path/to/Pokemon Snap.z64" --diagnostics
```

Use `DRI_PRIME=0` to skip the automatic preference and keep Mesa's default
presentation choice, with Vulkan following compatible loader order unless
explicitly overridden. Neither plain [Mesa `DRI_PRIME`](https://docs.mesa3d.org/envvars.html#envvar-DRI_PRIME)
form hides the other Vulkan devices. Missing or ambiguous support leaves
presentation to the session and driver. Ordinary Vulkan selection can
use another compatible adapter, including a software device if available;
without a compatible Vulkan device it fails. Without a usable graphical
session and OpenGL context, the application fails to open a window even if
Vulkan works. No Linux offload or physical GPU result is guaranteed by this
launch policy.

#### Exact Vulkan override

Use `--vulkan-device DEVICE_UUID[:DRIVER_UUID]` to require exactly one visible,
compatible Vulkan device. Use your local Vulkan inventory to obtain the UUIDs:
each is 32 hexadecimal digits, not all zeros, without hyphens. For example:

```sh
# Set DEVICE_UUID to the exact ID from your own machine.
./bin/35mmisle "/path/to/Pokemon Snap.z64" --vulkan-device "$DEVICE_UUID" --diagnostics
```

A missing, ambiguous or incompatible pin fails rather than selecting another
device. `--cpu-renderer` instead requires a compatible Vulkan CPU device and
cannot be combined with `--vulkan-device`. Both override the inherited
`GRANITE_VULKAN_DEVICE_INDEX` and leave OpenGL selection separate; neither
forces OpenGL to render on that Vulkan device.

For Windows, see [Windows GPU preference](BUILDING.md#windows-gpu-preference)
for the per-app High performance and Power saving settings for the executable
you launch. Check the two renderer identities separately there as well.

### Window and fullscreen controls

Launch the current source build without a mode flag to restore the last saved
display mode. To select a mode at startup, pass either `--fullscreen` or
`--windowed`, never both:

```sh
build/native-game/35mmisle /private/pokemonsnap.z64 --fullscreen
build/native-game/35mmisle /private/pokemonsnap.z64 --windowed
```

Use `--windowed` to recover from an unwanted fullscreen launch. The command-line
choice applies once per process, not again when the native host is recreated.
Press and release **F11** to toggle between windowed mode and actual borderless
desktop fullscreen. F11 is a host shortcut and still works with `--disable-input`;
it is separate from **F9** Snap Station printing. In either mode the game image
fits inside the available area at a centered 4:3 aspect ratio, leaving bars on
the sides of a widescreen display or above and below the image in a narrow window,
without stretching or cropping.

The current mode and last logical windowed rectangle (position and size) survive
normal close and native host recreation. Fullscreen does not replace that saved
rectangle. If the saved window would open entirely off-screen after a display
change, the game instead starts centered, at the saved size. Normal use and
recovery do not require JSON edits.

### Opt-in diagnostic labels
Add `--diagnostics` to an ordinary application launch; no configuration or JSON
editing is required:

```sh
build/native-game/35mmisle /private/pokemonsnap.z64 --diagnostics
```

The existing LUS/ImGui presentation draws a noninteractive high-contrast label.
It shows the application version and configured source revision, a stable run ID,
actual application epoch and scene/course entry (including its original raw
argument), GTL update/retrace/submission counts and clock frame, and the latest
offered native image's epoch/entry/frame ordinal. Scene ordinals and image
ordinals are different identities; neither is an invented GUI frame count.
Save status is the actual Boot open result and **boot-loaded** durable generation,
not current RAM, unsaved progress or an exhaustive Save-acknowledgement ledger.

There is no diagnostic gameplay key or interactive window to capture input.
Use the visible run ID together with epoch/entry/frame or GTL update as the report
marker: take a screenshot or note it when something happens, describe what you
observed and what you expected, and close the application normally.
The label updates only through existing native presentation; a stuck image can
therefore retain its last label. It does not independently animate or advance
the game. A real observed failure is marked `FAILED` in red, with its first
error retained even after scene and Host retirement; `none observed` is not a
correctness or sound-fidelity certification.

After normal cleanup/join, the selected application data directory contains
`last-diagnostic.txt`, a bounded private text report (under 4 KiB). Its retained
label text is also printed to standard error. The file is atomically replaced on each diagnostic run;
the run ID inside distinguishes it from an older run. On POSIX the exclusive
report is created with owner-only permissions (`0600`), independently of the
process umask, including replacement of an older report. One exclusively created
`last-diagnostic.txt.tmp` may remain if the process is killed while writing.
A pre-existing temporary file or output failure is refused and reported,
without overwriting that temporary file or the previous report; the process
returns nonzero. Non-diagnostic launches neither show the label nor write this
report. `--data-directory` selects the same storage as ordinary play.

For an unexpected exit, preserve that report before another diagnostic launch
replaces it. The console prints its location after cleanup. If you supplied
`--data-directory`, look there; the Windows default is normally
`%APPDATA%\35mmIsle\35mmIsle\last-diagnostic.txt` (the SDL preference directory):

```powershell
Get-Content (Join-Path $env:APPDATA "35mmIsle\35mmIsle\last-diagnostic.txt")
```

Paste the report and the relevant console tail; no JSON or save-file editing is
needed. Missing reports are not a reason to delete your profile or replay a
known failing course. Include a screenshot of visual faults when available.

The report includes no ROM/profile payload, inventory, credentials, telemetry
or public upload. Review error text for private filesystem paths before pasting
the relevant text into chat. **Audio fidelity remains unqualified:** playback
and these labels cannot prove or disprove a numerical/sample-rate defect,
including a reported `.35` issue. There is no audible-issue detector. Keep
observations about sound separate from the real error/status context.

For missing or unexpected playback, check the system's default output device
and mixer settings. To collect context on a subsequent run, launch with the
existing `--diagnostics` option and close normally to capture the report and
relevant console output. Note what you heard separately.
SDL still follows the system-default playback device. In the current source
build, a cold audio task no longer consumes Source retrace time; this timing
change is newer than the unchanged preview 9 archives. The report supplies
runtime context, not evidence of what was physically heard.

### Terminal evidence

`--terminal-report campaign DIRECTORY` or `--terminal-report cold-boot DIRECTORY`
enables passive observation on the actual shipping GAME-owner path. Normal play
leaves it disabled. Select an existing writable directory with none of
`report.json`, `terminal-save.bin` or `boot-load.bin` present; existing files,
FIFO destinations and a symlink output directory are refused.

After worker join and actual native/Host shutdown, the application writes
`report.json` and any available whole immutable canonical Save or completed-Boot
load image. These files may contain private profile data; keep them private.
The report reconciles Input request and transfer outcomes, display borrows, and
draw retirement for each application epoch. A drained draw or copied frame is
not a completed presentation.
The purpose selects a terminal evidence predicate, not scenes, inputs, progress
or automatic stopping. Closing before that predicate is complete returns 1
even if ordinary game shutdown succeeds; output failure also returns 1.

Native completion is not whole-run acceptance. Campaign evidence still needs
independent public pixels, including first-Mew acquisition timing. Cold-boot
evidence still needs a genuinely separate executable launch and exact equality
with the accepted full-campaign profile. OS process-tree, wait, pipe, sealed-image
and external-owner closure are separate. See [the ownership contract](development/admission/GAME_OWNER.md#passive-shipping-terminal-evidence).

### Native Snap Station

Add `--snap-station-directory PATH` to the application command, selecting an existing writable output directory. This configures an output-backed virtual accessory; it does not connect automatically. Press `F9` to connect or disconnect. Connect before opening Gallery, select the four photographs through ordinary GAME controls, then choose **Print**.

F9 is not a course, camera or diagnostic-label control. Without
`--snap-station-directory`, it only reports **no output directory configured**
in the window title; it does not connect a printer or request application exit.

Original Save and printer-reset commands retire the old application and host, then recreate them through normal Boot using the same saved profile. The native station captures sixteen completed 640×480 GAME-rendered passes into an exclusive job directory containing `sheet.bmp`: a lossless 2560×1920, four-by-four sheet. It does not synthesize substitute photographs or require a physical Snap Station.

The Diagnostic terminal window is blank after printing; output remains in its job directory. `Space`/Start publishes another identical `sheet-copy-N.bmp`; close the window normally to leave. Output errors fail explicitly rather than acknowledging a completed print. On Linux, a file-size limit leaves completed sheets intact; disconnecting or closing normally removes the unfinished sheet. [Actual Linux execution and limits](development/admission/SNAP_STATION.md#native-virtual-snap-station-and-original-diagnostic) remain separate from Windows runtime and physical-printer qualification.

