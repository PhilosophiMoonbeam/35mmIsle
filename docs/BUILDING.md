# Building the native runtime and tools

Build requirements, private engine preparation, host probes and Windows dependencies. Run all commands from the repository root.

[Project README](../README.md) · [Admission index](development/ADMISSION.md) · [Running the application](RUNNING.md) · [Testing and developer checks](testing.md)

- [Original runtime and tools](#building-the-original-runtime-and-tools)
- [Debugging a native test with OMP](#debugging-a-native-test-with-omp)
- [VPK0 decoding contract](#vpk0-decoding-contract)
- [Exact private C engine](#exact-private-c-engine)
- [Opt-in libultraship host probe](#opt-in-real-libultraship-host-probe-nonplayable)
- [Windows dependencies](#windows-static-runtime-host-dependencies)

## Building the original runtime and tools

Requires CMake 3.24+, a C11/C++20 compiler, Python 3.9+ for synthetic packaging tests, native thread support and a 64-bit target. Linux presets use Ninja; Windows presets use Visual Studio 2022 x64. The default build is independent of LUS and all game/reference checkouts:

```sh
cmake --preset linux-release
cmake --build --preset linux-release
ctest --preset linux-release
build/linux-release/35mmisle-rom check /path/to/pokemonsnap.z64
```

```powershell
cmake --preset windows-release
cmake --build --preset windows-release
ctest --preset windows-release
.\build\windows-release\Release\35mmisle-rom.exe check "C:\private\pokemonsnap.z64"
```

Debug presets are `linux-debug` and `windows-debug`. CTest executables exercise independently authored native memory, ROM identity, GTL clock/context policy, stackful processes, owned queues, VPK0, compiled-C continuations, typed sprites, packed-depth photo reductions, audio resources/readers/players/synthesis/effects, controller publication and checked save codecs/persistence/startup state; checks remain active in Release. The private game engine adds actual upstream C dispatcher, fade and camera/model computations with synthetic data. Public jobs never receive a ROM or extracted game content.

The shipping `35mmisle` target embeds its configured application version and
source revision for the opt-in [diagnostic label/report](RUNNING.md#opt-in-diagnostic-labels).
Reconfigure after source changes before producing a reportable build: the
configured revision is build provenance, not runtime Git inspection or a claim
that an executable is a qualified release. Diagnostics reuse pinned LUS/ImGui;
no extra library, private SDK state or diagnostic gameplay controller is added.

### Debugging a native test with OMP

On Linux, use GDB 14 or newer built with Python DAP support and ensure the
DAP-enabled `gdb` is on the PATH when launching OMP. The editor preset builds
with debug symbols. From the repository root, configure and build the test
before launching OMP:

```sh
cmake --preset linux-editor
cmake --build --preset linux-editor --target native-tests --parallel 2
```

Launch OMP from the repository root, then use its Bash tool. Build first; this
preflight prevents launching a missing or non-executable test artifact:

```sh
test -f build/linux-editor/native-tests && test -x build/linux-editor/native-tests && debug launch --adapter gdb --program build/linux-editor/native-tests
```

Only proceed after the program actually stops:

```sh
debug stack_trace
debug set_breakpoint --function test_arithmetic
debug continue
debug stack_trace
debug terminate
```

The launch stops at `main`; no startup init commands or debuginfod are used.
The second stack trace shows the stop at `test_arithmetic`. See
[the DAP configuration](../.omp/dap.json) and
[OMP diagnostics](testing.md#omp-diagnostics). This public native test needs
no ROM, assets, game or GUI. Respect the host's ptrace policy; do not bypass it.
The stack and breakpoint demonstration is not Windows runtime validation.

### VPK0 decoding contract

`isle::vpk0::decode(std::span<const std::byte> input, std::span<std::byte> output) noexcept` returns a `Result` containing `error`, `bytes_consumed` and `bytes_written`; its explicit boolean conversion denotes success. The caller owns bounded, **nonoverlapping** input/output storage; decoding performs no allocations. The lowercase `vpk0` header declares the output length. Invalid/truncated headers and insufficient output capacity fail before writes; a body error can leave partial output, which callers must not publish. Publish output only on success. Success stops at the declared output length and reports the logical consumed bytes rounded up from bits; trailing input, such as subsequent ROM data, is allowed. Nonzero sample-method values share the format's nonzero-method behavior, not an invented unsupported-method rejection.

Linux Debug/Release and Clang ASan+UBSan checks passed. Private differential checks matched all three recognized streams in the exact supported ROM against the pinned independent reference: 1,026,256 output bytes and exact consumed lengths. Truncated streams were rejected without publication. This validates decoding, not typed asset relocation or game integration; no raw game payload is a public fixture.

### Exact private C engine

```sh
cmake -S . -B build/native-engine -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DISLE_BUILD_GAME_ENGINE=ON \
  -DISLE_SNAP_SOURCE_DIR=/path/to/read-only/pokemonsnap
cmake --build build/native-engine --parallel 2
ctest --test-dir build/native-engine --output-on-failure --no-tests=error
```

Omit `ISLE_SNAP_SOURCE_DIR` to fetch the immutable authoritative commit privately. A supplied repository may have a different HEAD or dirty worktree: preparation reads exact Git objects, never working files or an upstream build. [`snap-engine-inputs.json`](../cmake/snap-engine-inputs.json) identifies seven immutable GAME source/header blobs, thirty-seven reviewed definitions, source/native hashes and narrowly versioned seam transformations. [`prepare_engine.py`](../tools/prepare_engine.py) emits C/provenance only inside the build directory and verifies original native support hashes. No SDK implementation/header is compiled, and complete GAME bodies are not committed or packaged. This is private development admission, not blanket MIT or redistribution permission.

Camera APIs own type-3 payloads and up to two matrices. `isle_game_camera_peek_matrix` borrows immutable kind without computing dirty caches; `isle_game_camera_compute_all` publishes matrix/reflection/normalization only after every calculation succeeds. Kind8 uses fixed Y-up and dirties on eye/target/roll, not up-only edits. Model APIs retain translate-only/kind-28 local caches or explicit renderer-contextual poses, independently of model-level placement. Pure preflight precedes mutation; native retirement joins actual work. Fixed words upload directly into word-swapped RDRAM only where a valid local or renderer-owned payload exists. Full scene/photo, actor assets and Windows 11 runtime qualification remain separate.

Native engine consumers disable MSVC identical-COMDAT folding with the transitive
`/OPT:NOICF` link option. Distinct Original callbacks can have identical compiled
bodies, but callback-family admission and process cancellation use their native
function addresses as identity. Keep this option for Release and Debug; dead-code
elimination (`/OPT:REF`) remains available. See Microsoft's
[`/OPT` reference](https://learn.microsoft.com/en-us/cpp/build/reference/opt-optimizations).


## Native LLVM RSP backend

Any build enabling RSP (including the full host/audio product) requires the
source-backed **LLVM 21.1.8** native X86 ORC JIT selected by
[`llvm-dependencies.json`](../cmake/llvm-dependencies.json). The selected
parallel-rsp `9ab776a2ce28899769c4f911403234cac62fc799` provides MIT SIMD/CP2
helpers; `src/rsp_llvm.cpp` provides generated scalar/control execution.
GNU lightning, its old JIT/allocator and Windows mman are not production inputs.
The public `isle::rsp::Machine` interface and existing CPU/consumer checks remain.

Prepare and compile the owned dependency once with a compatible native C++ ABI
and configuration (exact native MSVC toolchain/static CRT on Windows; GNU/Clang
with the same libstdc++ ABI on Linux). Keep at most two compiler jobs and use disk-backed storage;
do not point this at the old embedded Clang/debug-RSP tree or an arbitrary prebuilt
LLVM installation:

```sh
LLVM_ROOT=/path/to/owned/llvm-21.1.8-release
python3 -B tools/prepare_llvm.py --root "$LLVM_ROOT" --prepare
python3 -B tools/prepare_llvm.py --root "$LLVM_ROOT" --configure --build-type Release --cc gcc --cxx g++
cmake --build "$LLVM_ROOT/build" --parallel 2 --target LLVMOrcJIT LLVMX86CodeGen LLVMX86AsmParser LLVMX86Desc LLVMX86Info LLVMCore LLVMExecutionEngine LLVMRuntimeDyld LLVMPasses
python3 -B tools/prepare_llvm.py --root "$LLVM_ROOT" --seal-build
cmake -S . -B build/rsp -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DISLE_BUILD_RSP_PROBE=ON -DISLE_LLVM_ROOT="$LLVM_ROOT"
```

Windows Debug requires a separate owned Debug root for the matching `/MTd` CRT.
Linux Debug/Clang builds may reuse verified Release LLVM with the same native
libstdc++ ABI; the project's own Debug/sanitizer checks are unchanged.
For a new compiler-specific root, select its `--cc` and `--cxx`.
Preparation verifies the immutable archive/source inventory
and retains provenance/notices; it does **not** compile dependencies implicitly.
CMake rejects stale source/build receipts, wrong native targets and incompatible
CRT/compiler configurations. Runtime composition records the exact selected
LLVM source/build identities and bundles its own and selected third-party texts,
not a blanket MIT label. LLVM uses Apache-2.0 WITH LLVM-exception with separately
identified third-party portions. Historical pre-cutover proofs are not LLVM
runtime/performance qualification.

The artifact seal includes ordinary `build/lib` archives and, for a CMake
multi-config build, the selected `build/<configuration>/lib` output used by
Visual Studio. The selected Debug/Release configuration must be offered by the
generated cache; Release-only archives cannot satisfy a Debug seal. Required
components, generated headers, CMake exports and regular-file hashes remain
mandatory; selected library-root symlinks are rejected.

Hosted CI caches only the owned LLVM dependency root, never project/GAME builds,
SDKs or private inputs. Existing full-host jobs seed compatible Release LLVM for
the other checks; Windows Debug uses a separate `/MTd` identity. Keys include the
actual compiler SHA256, hosted image, native OS/architecture, CMake version,
absolute root and pinned source/preparation recipes, with no fallback keys.
Every cache hit uses `--verify-sealed` to check source/cache/compiler facts and
the sealed static-archive/generated-header/CMake-export inventory; matching hits
are not reconfigured. Cache misses compile with two jobs, then `--seal-build`
binds actual binary bytes before cache save. The owned root remains subject to
its 20-GiB capacity check. Native jobs allow up to 360 minutes for a cold source
build; this is not measured build-time or performance qualification.


## Opt-in real libultraship host probe (nonplayable)

`35mmisle-host-probe` links real LUS at `759b13401cd6903daa67a00a753066f791622e78`. Its default SDL3/OpenGL mode submits original procedural colored rectangles through the real renderer and tears down host owners before exit. With the private engine enabled, `--rom` exercises the actual intro sprite and selected C fade. With the audio option enabled, `--rom ... --audio` adds actual native dry SFX14/RSP synthesis and checked SDL output. These are independent bounded experiments, not full scene/game boot, original cue synchronization or graphics/photo fidelity.

The Linux development run used SDL3 **3.4.2**, OpenGL **and GLES2 development headers**, plus libzip, nlohmann-json, tinyxml2, spdlog, native threads and X11/EGL/Mesa support. GLES headers are needed by this dependency composition even though the probe selects desktop OpenGL (`USE_OPENGLES=OFF`). Supply these dependencies in a user-controlled prefix and/or through system packages. See the [Linux host CI recipe](../.github/workflows/native.yml) for Ubuntu packages and an SDL3 source build pinned to [`683181b47cfabd293e3ea409f838915b8297a4fd`](https://github.com/libsdl-org/SDL/tree/683181b47cfabd293e3ea409f838915b8297a4fd); distro package versions are not a fully locked release composition.

Clang **21.1.8** with the local distro fmt **10.1.x** failed in spdlog's compile-time error-handler formatting; this is the [upstream fmt compatibility defect](https://github.com/fmtlib/fmt/issues/4807), not a reason to disable logging, exceptions, format checks or sanitizers. The verified local replacement is stock fmt **11.2.0** ([`40626af88bd7df9a5fb80be7b25ac85b122d6c21`](https://github.com/fmtlib/fmt/tree/40626af88bd7df9a5fb80be7b25ac85b122d6c21)) plus stock spdlog **1.15.3** ([`6fa36017cfd5731d617e1a934f0e5ea9c4445b13`](https://github.com/gabime/spdlog/tree/6fa36017cfd5731d617e1a934f0e5ea9c4445b13)), built with `BUILD_SHARED_LIBS=ON` for fmt and `SPDLOG_BUILD_SHARED=ON`, `SPDLOG_FMT_EXTERNAL=ON` for spdlog. Rebuild spdlog against the selected fmt: replacing headers alone mixes fmt ABI majors, while spdlog retains its existing SONAME.

For current Linux PulseAudio behavior, build SDL from the pinned commit above in
a dedicated checkout. Apply the repository patches before configuring SDL with
`-DSDL_PULSEAUDIO=ON` and installing it into that dependency prefix:

```sh
git -C "$SDL_SOURCE" apply --whitespace=error \
  "$PWD/cmake/patches/sdl-pulse-missing-default.patch" \
  "$PWD/cmake/patches/sdl-playback-migration-rate.patch" \
  "$PWD/cmake/patches/sdl-playback-migration-loss.patch"
```

Stock SDL at that pin can crash when PulseAudio removes its last default device.
It can also send audio at 44.1 kHz after switching to a previously unopened
48 kHz default, adding another conversion. If the replacement cannot open
after removal, SDL can also discard queued audio on the old endpoint while
reporting a successful drain. Closing playback while the PulseAudio sink is
suspended can also hang waiting for the server to request more audio. The
patched build can abort that pending stream without waiting for the sink to
resume. Do not patch a shared system SDK. Verify which SDL library the game loads
at runtime.

Use **one coherent dependency prefix**, including the unrelated SDK packages. Selecting only `fmt_DIR` and `spdlog_DIR` in an overlay can leave another package's generic include directory ahead of the new headers. For a reused build, rebase every active cached package/include/library binding to the coherent prefix; preserve actual host-system bindings. Verify regenerated compile commands and actual loaded providers, not just package discovery. The local composition keeps both logging DSOs together under `lib` with `$ORIGIN` RUNPATH; the original shared SDK remains unchanged. It passes the full Clang native build, all 63 CTests and actual host logging/teardown execution. This is a verified development composition, not a new cross-platform minimum or a locked release dependency set; the separate Native LeakSanitizer finding is recorded in [component qualification](development/COMPONENTS.md#standalone-end8gallery23credits-components).

```sh
PREFIX=/path/to/user/dependency-prefix
cmake -S . -B build/linux-host -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON \
  -DISLE_BUILD_HOST_PROBE=ON \
  -DISLE_LUS_SOURCE_DIR=/path/to/read-only/clean/pinned-libultraship \
  -DCMAKE_PREFIX_PATH="$PREFIX"
cmake --build build/linux-host --parallel 2
ctest --test-dir build/linux-host --output-on-failure
```

The supplied LUS checkout must be clean at the exact pin; it is never modified. Omitting `ISLE_LUS_SOURCE_DIR` (or setting it empty) fetches the enforced immutable pin instead. Every configure exports committed bytes and applies exact-context lifetime/stb adaptations in fresh build-owned staging, then synchronizes changed bytes only into live private sources. Identical headers and generated stb implementation retain timestamps; an inventory removes obsolete owned inputs without deleting generated-only files. Pin/clean-source/patch/digest checks are not skipped. Retain the pinned `build/linux-host/host-renderer-resources` shaders/licenses when running the development binary. Do not enable upstream automatic vcpkg, scripting/TCC, MPQ or DLL loading.

For the explicitly observed Linux software-rendering path (prefix libraries shown under `lib`; adjust for your dependency layout):

```sh
LD_LIBRARY_PATH="$PREFIX/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
SDL_VIDEODRIVER=x11 SDL_VIDEO_FORCE_EGL=1 LIBGL_ALWAYS_SOFTWARE=1 \
timeout 90s xvfb-run --auto-servernum \
  --server-args="-screen 0 800x600x24 -nolisten tcp -extension GLX" \
  build/linux-host/35mmisle-host-probe --frames 240
```

For a visible Linux desktop window, use the same library/EGL/software environment without `xvfb-run`. `--frames` accepts 1–3600 (default 120); the process has an internal deadline and the example adds an external timeout. The probe writes its own host configuration/logs in LUS's application-data location, not game data.

The integration owner observed 240 real-renderer frames via Xvfb + Mesa llvmpipe + SDL3 EGL, colored geometry in a later frame and `HOST_OWNERS_RELEASED` before exit. The first captured frame was gray GUI startup; `FIRST_SUCCESSFUL_RENDERER_FRAME` means submission, **not pixel proof**. Default GLX context creation failed on that host; only the explicit EGL path is qualified by that observation. The Linux CI host requires bounded submission and owner-release markers; logs alone do not assert pixels. [Workflow 38766587623](https://github.com/PhilosophiMoonbeam/35mmIsle/actions/runs/38766587623) passed all ten jobs, including the full native MSVC static-runtime LUS/audio/RSP/engine build, twenty tests and four CLI helps at `ffde8a3`. Hosted Server 2022 compiler/component evidence does not qualify Windows private-ROM graphics/audio or Windows 11 runtime.

### Windows static-runtime host dependencies

For deferred actual-host setup, private data boundaries and optional runner operation, use the [Windows 11 agent handoff](../doc/WINDOWS11_AGENT_HANDOFF.md). Execute it only after Linux prerequisites and explicit owner activation; writing the handoff does not qualify a Windows host.

The full-host preset uses Visual Studio 2022 x64, static CRT dependencies and a frozen vcpkg source/registry/tool selection. In the **same PowerShell 7 session**:

```powershell
./tools/prepare_windows_host.ps1
$llvmRoot = Join-Path $env:LOCALAPPDATA '35mmisle-llvm-21.1.8-release'
python -B tools/prepare_llvm.py --root $llvmRoot --prepare
python -B tools/prepare_llvm.py --root $llvmRoot --configure --generator 'Visual Studio 17 2022' --architecture x64 --build-type Release
cmake --build "$llvmRoot/build" --config Release --parallel 2 --target LLVMOrcJIT LLVMX86CodeGen LLVMX86AsmParser LLVMX86Desc LLVMX86Info LLVMCore LLVMExecutionEngine LLVMRuntimeDyld LLVMPasses
python -B tools/prepare_llvm.py --root $llvmRoot --seal-build
cmake --preset windows-host-release -DISLE_LLVM_ROOT="$llvmRoot"
cmake --build --preset windows-host-release --parallel 2
ctest --preset windows-host-release
```

The script creates only its own checkout, refuses unowned/dirty/wrong-pin inputs, and verifies the vcpkg executable's size/SHA-256 before execution. It selects the installed VS2022 x64 developer environment and exports its actual compiler/SDK search paths, using the same environment mechanism as vcpkg. CMake repeats vcpkg verification before `project()` loads the toolchain. No floating bootstrap, overlays, automatic LUS vcpkg or binary cache substitution. The preset enables host, private engine, audio, RSP and canonical RDP; public CI needs no ROM. Compiler/CLI evidence and Windows 11/device runtime qualification remain separate; see ADMISSION.


The native LLVM dependency is compiled with MSVC and `/MT` (`/MTd` in a separate
Debug root), not a `/MD` prebuilt patched at application link time. The same
static CRT policy applies to the core Windows presets. Hosted Runtime packaging
still inspects every AMD64 PE's imports and rejects redistributable CRT imports.

### Windows GPU preference

On a hybrid Windows 11 PC, open **Settings → System → Display → Graphics**.
Add a **Desktop app** and browse to the exact extracted Runtime executable
you launch, `<extracted Runtime>\bin\35mmisle.exe` (not the ZIP, a shortcut,
or a different copy). Open its **Options**, choose **High performance** or
**Power saving**, and save. Completely exit and relaunch the app for the
change to take effect. If you move the installation, add the new executable
path. Use **Let Windows decide** to return to automatic behavior.

Without an explicit Windows preference, the product's NVIDIA and AMD exports
request high-performance graphics on drivers that honor them. They are
advisory: the Windows per-app choice takes precedence where supported, and
neither it nor the exports guarantee which OpenGL/WGL device the driver uses.
[AMD's export does not apply to Vulkan](https://gpuopen.com/learn/amdpowerxpressrequesthighperformance/).
The canonical Vulkan renderer selects separately from compatible devices
visible to the Vulkan loader. To require one exact device, use
`--vulkan-device DEVICE_UUID[:DRIVER_UUID]` (32 hex digits per UUID); an
unavailable, ambiguous or incompatible pin fails rather than selecting
another device. This flag does not select the OpenGL/WGL presentation GPU.

The hosted Windows build checks the PE exports and their values in the staged
and extracted Runtime, not which GPU renders on an actual Windows 11 machine.

### Preview8 candidate retention

The [native workflow](../.github/workflows/native.yml) keeps ordinary push and
PR packages runner-local. To retain a preauthorized candidate without a second
CI run, set the repository Actions variable `PREVIEW8_CANDIDATE_SHA` to the
full commit SHA **before** pushing that commit to the canonical repository's
default branch. Leave it set until that Native run finishes, then remove it.
Only the first attempt may retain packages through this path. For a commit
already pushed, or a failed retention attempt, use a separate manual dispatch
at the exact commit with `retain_preview8_candidate=true` after active CI ends.

Only the Windows and Linux full-host jobs retain their checked Runtime ZIP/TGZ,
exact composition, committed project source archive, candidate receipt and
SHA256SUMS for 14 days. Files may be downloadable before other jobs finish;
do not accept or use them until the exact run's full matrix passes. Download,
inspect, and smoke those exact files before separately authorized release
publication. Neither path creates a release or needs a write-scoped workflow
token. See [packaging boundaries](development/admission/RUNTIME_PACKAGING.md#preview8-native-llvm-composition-and-candidates).

