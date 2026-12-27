# Native audio production and bounded comparison evidence

Native audio resources, production, transport, and bounded comparison evidence.

[Admission index](../ADMISSION.md) · [Project README](../../../README.md)

## Contents

- [Immutable audio-bank resources and producer decision](#immutable-audio-bank-resources-and-producer-decision)
- [Private exact RSP task execution — bounded W06 evidence](#private-exact-rsp-task-execution--bounded-w06-evidence)
- [Native one-voice producer, actual audio RSP and checked transport](#native-one-voice-producer-actual-audio-rsp-and-checked-transport)
- [Shared synthesis and pre-CSP ownership qualification](#shared-synthesis-and-pre-csp-ownership-qualification)
- [Immutable S1 sequence resources](#immutable-s1-sequence-resources)
- [Native compact-MIDI event reader](#native-compact-midi-event-reader)
- [Native CSP integration and review corrections](#native-csp-integration-and-review-corrections)
- [Finite SoundPlayer lifecycle implementation](#finite-soundplayer-lifecycle-implementation)
- [Static shared wet-network implementation](#static-shared-wet-network-implementation)
- [Native chorus candidate and corrected capture custody](#native-chorus-candidate-and-corrected-capture-custody)
- [Clean public custom-FX phase-word matrix](#clean-public-custom-fx-phase-word-matrix)
- [Historical capture-replay required-work qualification](#historical-capture-replay-required-work-qualification)
- [Controlled RAW16 resource-to-voice dependency qualification](#controlled-raw16-resource-to-voice-dependency-qualification)
- [Controlled public-gain argument influence](#controlled-public-gain-argument-influence)
- [Native GAME sound admission and descriptor-volume corrections](#native-game-sound-admission-and-descriptor-volume-corrections)
- [Preview 5: descriptor-control portable products](#preview-5-descriptor-control-portable-products)

## Immutable audio-bank resources and producer decision

`audio_bank.hpp`, `audio_bank.cpp` and synthetic `audio_bank_tests.cpp` admit an original B1 wire-graph decoder, not SDK implementation or synthesis. Format facts come from authoritative `src/sys/audio.c:377–456` and `PR/libaudio.h` interfaces. All references remain explicit bank-relative/table-relative values until checked; native descriptors retain immutable bank/table owners, preserve aliases and signed fields, and keep runtime player/DSP state separate. Cross-type/overlapping records, relocated flags, negative counts, truncated coefficients/samples and invalid loop bounds fail without publishing an asset. Encoded sample bytes are retained, not decoded into prerecorded PCM.

Actual GCC and Clang ASan+UBSan private consumers both hydrated the exact supported ROM's BGM bank (42 instruments, 93 unique sounds, 84 waves) and SFX bank (one instrument, 400 slots, 306 unique sounds, 298 waves). Parent independently traversed the original wire graph and confirmed these identities/counts; no mutable extraction cache was authority. The selected looped SFX 14 closure matched: ADPCM book order 2/four predictors, loop 35,168–77,952/count `0xFFFFFFFF`, envelope 0/−1/6,000 µs, encoded extent 43,858 bytes. Sample content identity is SHA-256 `5bfc4fda60a4f28a9469d5a2462179b6a0512305fa156345d959e932627b25f5`; no bytes or audio were published.

Nine local tests passed in GCC Debug/Release and Clang ASan+UBSan. Bank regressions exercise aliased native identity, retained bare views through moves/input-owner release, signed extrema/indefinite decay, non-frame-aligned loops, exact final-coefficient/sample boundaries, oversized books, conflicting records, relocated input, optional slots, ADPCM alignment bytes and RAW16 loop/sample extent. At [`efc7610d331bd6ca09f3196410f1f673335fd52b`](https://github.com/PhilosophiMoonbeam/35mmIsle/commit/efc7610d331bd6ca09f3196410f1f673335fd52b), [run 38671436033](https://github.com/PhilosophiMoonbeam/35mmIsle/actions/runs/38671436033) passed all nine jobs, including these nine tests under native MSVC x64 Debug/Release, actual Linux LUS host and CPU-Vulkan. No native sound producer, synthesis, device playback or Windows 11 qualification is implied.

An independent read-only bank-decoder reviewer found no material findings in signed arithmetic, alias/lifetime closure, shared-loop extent checks, record conflicts or allocation-failure publication. It ran no gates; compiler/runtime evidence above belongs to the integration owner.

Competing audio planner/reviewer assessments agree on the next implementation boundary: **native staged sound/player/voice producer → explicit eight-byte ABI1 commands/state → exact private `aspMain` coprocessor execution → owned PCM → checked transport**. The bounded first stimulus is actual looped SFX 14 with live pitch/pan and stop/release, not a fixed tone, recorded playback or captured-command replay masquerading as a producer. Separately licensed HLE is a private comparison candidate, not an MIT production dependency. Coprocessor execution does not supply `alSndp`/`alCSP` allocation, sequencing, envelopes, oscillators, effects or quotas.

The original retrace/AI/task phases remain distinct from gameplay and host presentation. Preserve lagged original AI occupancy, returned synthesis rate, bootstrap credit versus actual completion, and signed L/R averaging toward zero rather than temporal half-rate output. LUS's existing void playback can hide discard/prefix acceptance. The separately implemented checked leaf below retains complete PCM on backpressure and distinguishes SDL's accepted copy/stream drain from endpoint playback; it does not pretend to replace the legacy LUS bridge. Resource hydration and virtual reference capture alone do not close W12 or authorize full scene boot.

## Private exact RSP task execution — bounded W06 evidence

**Backend scope:** the execution evidence in this section used the historical
GNU lightning backend. Preview8 now uses source-backed LLVM 21.1.8 and only the
selected MIT parallel-rsp helpers; see [current composition](RUNTIME_PACKAGING.md#preview8-native-llvm-composition-and-candidates).
The following source-specific measurements and old notice statements remain
historical, not qualification or requirements of the new backend.

`isle-rsp` and `35mmisle-rsp-probe` use `parallel-rsp@9ab776a2ce28899769c4f911403234cac62fc799`, archive SHA-256 `e03ad7e3277a9f763aab0aff86da350cf93fecb66ef7f616298d84755fa6275d`. The explicit library-only JIT/SIMD composition selects the core's MIT license, **not** an MIT license for statically linked GNU lightning (LGPL-3.0-or-later) or other bundled material. Full original archive/notices and six exact-input adaptation hashes remain build-private. Public tooling contains original native adaptations; substantial GNU assembler matching bodies are read from exact private spans, not embedded publicly. No release/package approval follows.

Original `Machine` owns DMEM/IMEM/CP0 and borrows stable 8-MiB word-swapped RDRAM, never host pointers disguised as console addresses. Original CP0/DMA code replaces upstream plugin services. DMA validates all rows before transfer, preserves separately programmed pending latches, supports both directions/count/skip/alignment/same-bank wrap and yields for IMEM invalidation. SP status, semaphore and interrupt state are explicit. RDRAM/XBUS DPC delivery retains partial packets and calls the bounded host sink only after returning from generated code. Each compiled basic-block entry—including internal backedges—consumes budget. Compilation errors return explicit failure before generated-frame unwinding. FullSync counts observed commands; **no DP timeline completion is implied**. Current admission is graphics/type 1/flags 4 only, without cycle timing, single-step execution, audio or yield/resume.

### Exact private input reconstruction

One read-only admitted US ROM snapshot supplies boot/text/data. `gRspBootCode` is the actual 256-byte RAM buffer loaded from **ROM `[0xB70,0xC70)`**, SHA-1 `95f758ce017375682479347697d0904896b1e3c5`; it is not the linked `rspbootTextStart` alias. Reconstruct original main loading `[0x1000,0x46270)` → RAM `[0x400,0x45670)` and entry-cleared BSS `[0x45670,0x9A8C0)`. Thus declared 0x800-byte graphics data includes real adjacent line data, and line data includes 0x410 bytes of actual cleared BSS—not invented padding or adjacent `app_render` ROM. Task words, matrices, viewport, vertices and display-list words serialize explicitly in canonical order.

Independently authored geometry uses fractional nonidentity projection/modelview, custom `SPECIAL_1` recalculation, signed integer/fractional partial combined-matrix writes and in-list graphics→line→graphics reload. Actual successful runs:

| Case | Cold repeats | DMA reads | DMA writes | IMEM writes | Packets / words | FullSync | Final SP status |
|---|---:|---:|---:|---:|---:|---:|---|
| Fractional / partial matrix | 2 | 14 | 1 | 4 | 15 / 74 | 1 | `0x203` |
| Graphics → line → graphics | 2 | 27 | 3 | 10 | 24 / 114 | 1 | `0x203` |
| Matrix warm after reload | 0; one warm run | 14 | 1 | 4 | 15 / 74 | 1 | `0x203` |

### Findings, corrections and exercised gates

- Independent DMA/DPC review found completion incorrectly overwrote separately programmed SP/RAM pending latches, and retained single-step status could be ignored on warm execution. Three consumer-visible regressions failed before correction and passed afterward. JIT safety and initial fixture reviewers reported no material static findings; they did not execute gates.
- First actual fixture execution proved its analytic Y sign wrong. DMA-time private DMEM observation confirmed combined/partial matrix values; original viewport Y points downward. Corrected the independently derived expected coordinates without loosening quantization bounds. Deleted an assertion on an ignored FullSync operand rather than pinning its scratch value. Line execution temporarily narrows scissor to transformed endpoints; checks now bound it analytically and require restoration before graphics. Semantic repeat comparisons exclude ignored NOOP/sync operands.
- Full dependency-source Clang ASan+UBSan exposed unaligned x86 instruction-immediate/relocation stores and negative signed LUI left shift. Exact private adaptations use byte-preserving `memcpy` and representable signed multiplication, respectively; no alignment/shift sanitizer suppression. Standard case labels replace two GNU-only range labels for native MSVC.
- Clang's function-type sanitizer read eight bytes before a page-aligned foreign JIT entry. `addr2line` and disassembly identified its `0xC105CAFE` cookie read before the indirect call, not an emulated-memory read. Only that function-cookie check is excluded on `CPU::enter`; ASan and other UBSan checks remain on source. Generated machine instructions are uninstrumented. The upstream conditionally-supported `offsetof(CPU,state)` warning remains visible.
- GCC Release and fully source-instrumented Clang ASan+UBSan passed all ten tests and all five real private tasks after corrections; GCC Debug had also passed all ten tests and five tasks. Release output exercised a Unicode/spaces directory. At `9790c05c59a658f9ac3333c3f37f2e0ff06d3c36`, [run 38674141821](https://github.com/PhilosophiMoonbeam/35mmIsle/actions/runs/38674141821) passed seven of nine jobs; both native MSVC RSP builds failed parsing the standard `xor` token in `rsp/vfunctions.cpp:590`. [Microsoft documents `/permissive-` as required](https://learn.microsoft.com/en-us/cpp/cpp/bitwise-exclusive-or-operator-hat?view=msvc-170). The dependency receives that conformance flag without changing/suppressing the operator or removing the failing target. At `3e478d80d34a30c8f456ed43430587b95a2c923c`, [run 38675299538](https://github.com/PhilosophiMoonbeam/35mmIsle/actions/runs/38675299538) passed all nine jobs, including native MSVC x64 Debug/Release ten-test suites and the combined RSP/RDP renderer and exact shader compiler build. CI supplies/uploads no ROM or extracted payload. Hosted Windows Server 2022 is not Windows 11 or Windows Vulkan runtime qualification.

Raw private packet files and metadata are retained separately; no ROM/RDRAM/DMEM/IMEM dump is published. Independent RSP/frontend/hardware parity, private original game frames, full custom-matrix coverage and photography remain unqualified; W06 remains open.

### Actual emitted-packet Vulkan / independent CPU raster differential

The original two-flag `--render-out` implementation performed explicit after-SP replay of two validated captures. It admitted only an untextured, no-Z, shade-only 64×48 RGBA16 workload at `0x300000`. Each case owned separate RDRAM initialized to `0xA5` and hidden memory initialized to zero; this was **not** shared production memory or a coherency claim. Stable packet spans survived real renderer `idle()` and successful `vkDeviceWaitIdle()` before readback. The persistent shared-memory cutover below supersedes that implementation, not its historical evidence.

Actual llvmpipe CPU Vulkan completed both cases. Parent read the actual images: fractional/partial writes move the two shaded triangles; the reload case restores graphics after the temporary line scissor. Each case's entire 6,272-byte guarded color snapshot and 3,136-byte hidden snapshot matched separately executed `angrylion-rdp-plus@31bdb1f0a79dd726017a38432540c6b5db0fa117`: **18,816 bytes, zero differences**. Reference remains private under its old MAME noncommercial/source-disclosure terms, never port-linked/MIT or distributed. This is independent **RDP** agreement, not independent RSP, hardware, VI, scene or photo evidence.

| Synthetic capture | Guarded RDRAM SHA-256 | Hidden SHA-256 |
|---|---|---|
| Fractional / partial matrix | `7ebc63ef37ea36523899011d47e684b008bb6c00362737ec9e9453df06c01e4f` | `b390c072c2648db69f910c99c12c88bf034a8d554c6cc3aeae499fa3554c4abe` |
| Graphics → line → graphics | `897f940e1c1c180bc746dce95a688e11fd1415f99933e8233463f6929494189e` | `20fe53a3d52a7cf9b7d4b899a27d007d0e713efb969d1029def7fa73ed8d85d0` |

## Native one-voice producer, actual audio RSP and checked transport

At the bounded one-voice stage through `f5d0574475a64f550df187837f2fab7039539bc1`, original `audio_sfx.hpp/.cpp`, its synthetic ownership regressions, `audio_probe_fixture.hpp/.cpp`, `audio_probe.cpp`, `audio_transport.hpp/.cpp`, `audio_host_probe.hpp/.cpp` and `rom_snapshot.hpp/.cpp` were admitted for development use. The subsequent shared-service cutover is recorded separately below. No SDK producer body/header is imported, compiled or translated. Original coefficient data and actual `aspMain` remain private-ROM inputs; the existing RSP/GNU-lightning license boundary remains unchanged. Nothing new is installed or release-packaged.

The producer emits live ABI1 ADPCM/resample/envelope/interleave/save commands for one dry voice. It owns stable word-swapped RDRAM, retained immutable resources and bounded staged controls. Execution and PCM ownership are separate: one outstanding task or PCM lease, terminal failure poisons DSP state until quiescent reset, stale identities release nothing, and backpressure retains the completed lease. There are no service-time allocations, CPU ADPCM rendering, captured-command playback or per-task RAM snapshots.

Private original-ROM queries established float32 duration conversion, original eight-bucket rate coefficients/fraction 65535, low-bit-first float32 CPU gain exponentiation, and raw per-delta callback deadlines distinct from floor-16 DSP parameter time. Supplemental interrupted-ramp queries supersede the earlier provisional directional target clamp: before nominal completion the CPU estimate can overshoot its target; at completion it snaps to target without automatically restarting the DSP envelope. Actual retained 80-byte DSP state has eight independent gain lanes, not one CPU current-volume field. These observations qualify exercised inputs, not an exhaustive numeric-domain or unrelated resource-class proof.

A private consumer compiled the actual native production math and matched **308 unique original observations**: 61 durations, 64 interrupted CPU-current values and 183 packed rates, with zero mismatches. Parent independently verified 250 retained source/binary/input file identities across three original-oracle manifests, plus all 504 categorized artifacts and five provenance files from the 168-task actual DSP-state experiment. Captures and payloads remain private.

The original SDK producer was then executed with continuously retained actual RSP state, not an HLE snapshot loaded before every task. The full capture completed 1,770 tasks; the isolated comparison starts at reset task 373 and includes actual stock controls, loops, stops and four generations. Both producers use the same pinned RSP implementation: this is producer agreement, **not independent RSP or hardware parity**.

| Private comparison | Different PCM bytes | Different stereo frames |
|---|---:|---:|
| Before loop-history correction | 480 | 243 |
| After correction and current shared-snapshot/bulk-PCM cutover | 0 | 0 |

The defect decoded the compressed frame whose first sixteen samples were already restored from immutable loop history. Advancing the compressed source by nine bytes corrects the restart; no tolerance or expected-output weakening. The complete 1,397-task comparison covers 745,440 stereo frames / 2,981,760 bytes; both SHA-256 values are `b27d8a0e8c449532754bf341336df22987d8e14e90d15c126b1716ad5fb023fc`. Current z64, Unicode/spaced-path v64 and n64 inputs all reproduced those bytes. Original ROM SHA-256 remained unchanged.

### Partial loops, explicit player volume and final bus mixing

The native source now admits bounded partial ADPCM loop boundaries. Actual SFX32 loops over samples 356–20529: the restored aligned history skips four prefix samples, supplies the remaining twelve, and continues at compressed byte 207 (source frame 368). Decoder work rounds up to complete compressed frames while copying only logical samples. Every actual LOOP restore rebinds `SETLOOP` immediately; treating that shared microcode context as a task-lifetime cache caused a real address fault in the short-loop fixture and was corrected, not suppressed.

Direct player volume now overrides the resource default. The producer accepts that domain explicitly; game sample/global scaling remains in the game-facing session adapter and is not applied twice. A captured live volume change established a 1-ms gain transition; implementing an immediate step differed by 109 bytes in one task. The corrected full Sound32 calendar includes pitch 0.5/1/1.5, live pitch/pan/volume, four starts, releases and replay.

Finite repeats retire by saturating consumption after the enclosing task-relative 160-frame outer pull, not per decoder subchunk or individual wrap. Client subdivisions preserve that grid. At encoded exhaustion, the next outer pull is silent rather than consuming residual decoded frame history. The real final wet-to-dry `MIXER(0x7fff)` commands remain necessary even with zero wet input: their fixed-point destination scaling is not an identity. A diagnostic established identical mono, dry buses and envelope state before that omitted operation; restoring it removed the observed 1-LSB errors without an output tolerance.

| Additional private original/native comparison | Tasks compared | Stereo frames | Different PCM bytes |
|---|---:|---:|---:|
| Full SFX32 calendar, reset 373 onward | 1,777 | 948,320 | 0 |
| Twenty authored/copied partial-loop cases | 1,700 | 906,544 | 0 |

Both SFX32 streams have SHA-256 `cafb42b18c2b8ae57c54a8c278617674b284aa7288a90ce9c0e84d3c92964250`. The twenty-case concatenation has SHA-256 `4f87475e7cfbad514b84aae2d2130bcee61a38231412f9f3f9f1d017813389dd`; all 1,700 ADPCM 32-byte histories and resampler four-sample-history/fraction 10-byte windows also match. Those cases cover two nonconstant authored patterns, copied original resources, partial starts/ends, counts 0/1/2/infinite, controls, stop/replay and silence. They executed 10,960 actual native RSP tasks including idle calendar replay, with terminal `0x203` and no DPC. Full unrelated state-window equality, all possible loop lengths/counts/pitches and independent RSP/hardware parity are not claimed.

A separate byte audit rehashed all 319,035 original partial-loop capture files and all 275,233 mixed-priority query blobs without missing/hash mismatches, plus declared source/binary/input identities. Preferred clean original-loop harness snapshots are retained and verified. Four overwritten versions from the initial BGM-contaminated failed attempt survive only as identity records, not recoverable source/binary snapshots; that attempt is not a qualified reproducible oracle. Payloads and native/reference executables remain private.

After this cutover, full GCC Debug/LUS, GCC Release and source-instrumented Clang ASan+UBSan builds each passed all eleven tests. Release and sanitized public Sound32 runs each generated, accepted and stream-drained 332,800 frames across 520 tasks; their 1,331,200 PCM bytes matched exactly. The migrated combined LUS caller also completed 120 visible intro frames / 119 C updates and drained 69,120 audio frames, using one read-only ROM admission; the owned-display capture showed the centered sprite, RGB fade and terminal black frame. These remain software EGL and SDL dummy observations, not physical playback.

Published [`f5d0574475a64f550df187837f2fab7039539bc1`](https://github.com/PhilosophiMoonbeam/35mmIsle/commit/f5d0574475a64f550df187837f2fab7039539bc1) passed **all ten platform jobs** in [workflow 38704006390](https://github.com/PhilosophiMoonbeam/35mmIsle/actions/runs/38704006390), including the full native MSVC static-runtime LUS/audio/RSP/engine build, CPU tests and CLI helps. This extends compiler evidence to the partial-loop/volume cutover, not valid-ROM or device execution on Windows 11.

Actual integrated Linux evidence:

- GCC Debug built full LUS, engine, RSP, producer, CLI and transport; all eleven CTests passed. Public raw CLI completed 400 tasks / 256,000 frames with pitch, pan, stop and replay; every SP terminal status was `0x203`, with no DPC packets.
- GCC Release and Clang ASan+UBSan engine/RSP/audio configurations also passed all eleven tests and actual 128-task / 81,920-frame checked-dummy execution with controls, stop and replay. Sanitized actual graphics/line execution passed all five tasks. Two original-code Clang diagnostics were corrected by a nonshadowing destination name and explicit checked signed-byte conversion, not suppressed.
- Public `--play` submitted and drained 15,360 actual native frames through SDL3 3.4.2 `dummy`, source 32,006 Hz to 44,100-Hz S16 stereo. Its raw source PCM exactly matched the no-play path. A separate actual-RSP consumer filled a paused 2,048-frame bound, observed repeated `WouldBlock` without changing accounting or retiring its lease, rejected an early build, resumed and accepted 3,072 frames exactly once, then flushed/drained while preserving the host SDL reference.
- The SDL leaf's separate private runs additionally exercised 48,000-Hz F32 conversion, abort, oversized input, post-finish rejection, unavailable driver, synthetic removal and event-filter rejection. Synthetic removal is not physical unplug or endpoint-liveness evidence. At that stage the selected leaf used one enumerated physical endpoint and no Null fallback; its removal-watch lifetime relied on the audited SDL3 3.4.2 dispatch/removal fence.
- Combined real LUS/SDL3 EGL software rendering and actual native RSP-to-dummy audio completed 120 intro-asset frames / 119 original C updates, 107 audio tasks and 68,480 accepted/drained source frames. Parent inspected the owned-display video: centered original sprite, RGB fade and black terminal state. A syscall trace observed **one** `O_RDONLY` ROM open for both consumers. The 16-MiB snapshot was released before frames; audio watch/stream, C users, GPU/cache/host and asset storage retired in their required order.
- Unicode/spaced-path v64 and n64 combined-host runs also completed their 120-frame presentation/fade and stream/owner teardown with one read-only ROM open each; parent inspected both videos. The v64 trace's octal-escaped UTF-8 pathname initially defeated the private harness's literal matcher; decoding the existing successful trace fixed the evidence filter without rerunning the host or changing project code.
- Migrated RSP CLI executed all five original graphics/line tasks successfully for each z64/v64/n64 input. Eleven public audio argument/device/output rejection cases returned failure, preserved existing raw output and did not expose the private input pathname. An explicitly unavailable SDL driver failed admission without a real hardware attempt.
- A synthetic header-only image of the correct 16-MiB size failed whole-image admission. A separate actual-RSP run under a 4,096-byte file limit failed raw output and left no success metadata; it did not claim completion or open audio hardware.
- Independent transport/Session/CLI/host/snapshot source review reported no confirmed defects; it executed no gates. Runtime evidence above is separate from that review.

The checked SDL leaf is composed directly into the LUS host session, not falsely registered as its legacy void-playback backend. Host queue pacing and quota 640 are explicitly experimental; they are not original guest AI occupancy, VI timing or original cue synchronization. Physical audio opens previously failed EACCES and were not retried. No hearing, hardware-GPU, Windows audio, Windows 11, full title/menu/course, BGM/effects or complete W12 qualification follows.

### System-default playback selection

A Windows preview 8 user reported monitor-speaker output instead of the system
default. The zero-device policy had explicitly selected the first enumerated
physical endpoint. Corrected builds open `SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK`;
nonzero explicit physical requests remain enumeration-validated, pinned and
fail-closed without fallback. Default playback retains the logical SDL handle
while SDL migrates its physical backing. If no playback endpoints remain after
removal, the run fails instead of reporting successful submission or drain to
SDL's discarded output. The pinned Linux SDL build also refuses to open playback
on an already lost endpoint. PulseAudio termination of the active playback stream
fails that run and releases it without waiting for more output, even when other
sinks remain. Removing a sink can still migrate playback to a healthy replacement,
including when PulseAudio's own stream rescue is disabled. The diagnostic physical
ID is zero, meaning unspecified; name and format are opening snapshots.

The native transport regression passes actual SDL dummy PCM queue, backpressure,
flush/drain, retained-reference and invalid-explicit-device checks. A separate
isolated PulseAudio test used two real software null sinks: SDL enumerated B
first, but the default stream opened on A while an explicit stream stayed on B.
Changing the default to B moved the same logical default handle; observed
backend sink-input routes agreed. Removing B moved default playback back to A
while the pinned stream failed disconnected and refused further PCM or fallback.
Both original consumer and private server exited zero and were reaped.

The first private server bootstrap lacked its protocol-support library search
path; its bounded negative and normal signal retirement are preserved separately.
Only the private module lookup was repaired before the successful routing check.
No system audio service/settings, user profile or physical endpoint was changed.
This proves software selection and migration, not Windows 11 physical routing,
hearing, hardware unplug or Original audio fidelity.


## Shared synthesis and pre-CSP ownership qualification

The frozen pre-CSP implementation (V8) replaced the former one-sound implementation without aliases or compatibility producers. Its original MIT code separates retained `SoundId`/`WaveId` catalog entries, 42 logical descriptors, 22 physical filter histories, three generic client calendars and a single task/PCM owner. One game SoundPlayer has ten descriptors and measured default priority 5; the two original 16-voice sequence contexts were not implemented by substituting SoundPlayers. The following runtime evidence qualifies V8, not the later CSP implementation described below.

Catalog packing preflights every admitted resource, alignment and address extent before its first RDRAM write; aliases retain the immutable bank/table owners. The service uses bounded CPU shadow banks and publishes one shared command graph. Successful publication commits predicted CPU state; terminal execution only changes the executing/PCM lease or poison state. Completion never restores old CPU state over newly staged controls. Foreign/stale task tokens cannot retire current ownership; reset requires quiescence and does not recycle task serials or the RDRAM allocation.

Each registered SoundPlayer owns a separately allocated pair of typed CPU checkpoints. Calendar metadata remains in the common banks; dispatch receives the selected bank explicitly. Shadow preparation copies common state and only registered typed checkpoints, without per-service allocation or shared mutable checkpoint aliases. Registration preflights storage, descriptor capacity and identities before publishing through the same active-bank index. Quiescent reset invalidates registrations before releasing typed storage; external handles cannot dereference a freed pair.

The native calendar compares raw deadlines before floor-16 parameter times and uses newest client registration only to break equal raw deadlines. Quiescent `set_player_deadline` changes the raw deadline without rewriting microsecond envelope history. The SoundPlayer uses authored attack DSP duration with a pitch-scaled callback deadline; release scales both domains. These are implemented native contracts; the older shared-bus collector does not independently admit their complete original clock semantics, for the reason below. Source-rate calculations use 32,006 Hz; the observed DAC is approximately 32,006.451 Hz, not proof of host/device timing.

Current GCC Debug with full LUS, GCC Release and Clang ASan+UBSan each passed all sixteen applicable CPU/coprocessor tests. Transactional regressions cover allocation-failed registration, a later client's failure after earlier progress, dirty-shadow retry, explicit shadow selection, lease-time staging and reset invalidation. The staged-control assertions inspect emitted left-zero/right-positive gain targets, not merely continued playback. Protocol acknowledgements in these tests are not actual audio execution evidence.

Current Release and sanitized standalone runs each generated and accepted/drained 332,800 frames across 520 ROM-RSP tasks with pitch/pan, stop and replay. Every terminal was `SP=0x203`, with no DPC packets. Their 1,331,200-byte PCM outputs exactly match the preserved identical scenario, SHA-256 `85308dc9199fbebfb11427575ce098d188e69f7254baead9a5ba68ba1786d7e2`. Owner-qualified task serials were contiguous from 1 through 520. The current frozen shared implementation also reproduced both complete qualified dry Sound14/Sound32 calendars: 3,174 actual tasks, 1,693,760 stereo frames and 6,775,040 byte-identical PCM bytes.

At that shared-service cutover, the combined LUS/SDL3 EGL caller completed 120 visible intro frames, 119 C updates and 108 actual audio tasks / 69,120 accepted/drained source frames. The integration owner inspected its private display capture: original centered sprite, RGB fade, then black. One read-only ROM open served both consumers; the snapshot, audio, C, renderer/cache and resource owners retired at their respective fences. SDL `dummy` drain is not DAC, hearing, original cue synchronization or full-scene proof.

All twenty unchanged authored/copied partial-loop cases also passed through the corrected shared service: 10,960 actual retained-RSP tasks including idle, 1,700 selected tasks, 906,544 frames and 3,626,176 PCM bytes. All 1,700 ADPCM32 and 1,700 resampler-history/fraction10 comparisons matched; aggregate PCM SHA-256 remains `4f87475e7cfbad514b84aae2d2130bcee61a38231412f9f3f9f1d017813389dd`. The earlier frozen shared revision received an independent 334-artifact / 54,383,976-byte parent audit with zero errors; subsequent revision evidence is retained separately. Unrelated opaque state bytes are not asserted equal.

An independent original-reference audit checked 612,506 inventoried regular files / 5,507,229,860 bytes across fifteen SoundPlayer, active-replacement and sticky-control captures, plus 594,015 actual-event artifact declarations. All 8,000 actual tasks and reconstructed PCM summaries matched; no inventoried hash/size mismatch or unavailable declared artifact remained. Nine historical mutable-path identity mismatches resolve to byte-exact retained version snapshots, not rewritten expected identities. This establishes recoverable versions, not independently proven historical before-edit timing. Older protected-input million-file checks remain metadata-only plus selected hashes. Same-core software comparison is not independent RSP or hardware validation.

A separate short-envelope numerical defect remains open. Public original/native queries expose one-unit packed-rate differences; three legal pan controls halfway through a 32-frame attack amplify the discrepancy into different CPU gain origins. Three authored high-amplitude ADPCM inputs produce actual PCM differences over retained 224-frame windows. Broad passing calendars do not discharge this counterexample. No fitted constant, blanket ULP adjustment, output tolerance or expected-output rewrite has been admitted.

**Reference-boundary correction:** the older shared-bus collector used undocumented SDK object offsets to discover callbacks, label clocks, select physical bindings, attribute per-source state and actively rewrite selected deadlines/player-list links. Its raw-clock, exact rephase, saturation-assignment and owner-qualified attribution claims are quarantined as public-interface-only evidence. Historical raw commands, command-addressed bytes, PCM comparisons and custody hashes remain recorded facts, not proof that those stimuli respected this admission boundary. No SDK producer body/header import was established by this finding. Replacement collection binds actual game construction to public registration and naturally invoked, documented callback arguments/returns without opaque-field access; unrelated public CSeq evidence is unchanged.

Full native allocation, shared-bus and client-policy differential closure is tracked separately in Beads. This cutover is not full W12 completion, BGM/effects/AI readiness, Windows 11 runtime qualification or release approval.

## Immutable S1 sequence resources

`audio_sequence.hpp/.cpp` extends `isle-audio-bank` with an original retained S1 catalog, not an event decoder or sequencer. Wire facts were checked against the lawful exact ROM and authoritative game-side resource calls: ASCII `S1`, a BE16 count, then eight-byte file-relative offset/declared-length entries. The actual catalog has 37 entries, not 38; there is no invented kind field or 32-bit count. Numeric bank labels differ from `AuSettings` field names: the BGM bank is at `0xAFEEE0`, while the existing proven SFX bank is at `0xBA6C20`. The game source's misleading load-comment is not ownership evidence.

Hydration checks the complete table and both raw/even-DMA extents before publishing an immutable asset. It retains bounded aliases, overlapping views, gaps and the caller's byte owner, without payload copies, relocation or CSeq validation. Declared length remains distinct from an odd-length DMA padding byte. No per-consumer player or DSP state is created.

GCC Debug/full LUS, GCC Release and Clang ASan+UBSan passed all fifteen applicable tests after integration. Separate optimized and source-instrumented private programs admitted the real ROM, decoded all 37 entries and compared every offset, length, declared payload byte and DMA padding byte against independently extracted metadata. Totals: 61,806 declared bytes and 61,828 DMA bytes. Each zero-copy view remained valid after both the ROM snapshot and caller byte owner were released; final catalog release retired the retained input. No compressed-event, BGM playback, device or hardware qualification follows.

## Native compact-MIDI event reader

`isle-audio-sequence` adds original MIT `audio_cseq.hpp/.cpp` and independently authored grammar/transaction regressions. It borrows only the declared S1 payload; the catalog or another immutable byte owner must outlive every reader/checkpoint. Sixteen track cursors and a reader-local, physical-offset-keyed counter overlay are value state, not shared mutable input. Each call returns one encoded event; callers must bound zero-time loop draining. Start/step failures publish no partial cursor, clock, counter or event change. No per-event allocation, decompression buffer or whole-reader speculative copy is required.

Executed original public interfaces, not SDK bodies or opaque object fields, establish MIDI durations, tempo, running status, slot/channel independence, lower-slot ties, track/final end and loop controls. CURRENT zero resets to INITIAL and falls through; CURRENT 255 repeats unchanged over the observed prefixes. Pattern bytes are physical, not recursively expanded. Encoded length zero copies exactly 256 bytes; bounded distance `FFFF` is supported despite the manual's smaller stated maximum. After decoded `FF 2D`, six loop payload bytes come directly from primary storage: mutation targets primary CURRENT, jumps anchor at primary payload end, and an active backup tail survives. `FF 2E` instead consumes its trailing bytes through ordinary pattern decoding.

All 37 reference inputs were byte-bound to actual ROM S1 entries. The native Debug, optimized and Clang ASan+UBSan consumers matched **112,733** meaningful original public events exactly, including delta, cumulative tick, MIDI fields, note duration and tempo. Eleven streams terminated; twenty-six comparisons stop at their recorded 4,096-event limits. The three complete native calendars are byte-identical. Native track provenance, undefined SDK padding, deliberate post-terminal calls and marker/SetLoc behavior are not asserted equal.

An additional private consumer matched 31 valid base authored calendars / 1,232 events and 80 complete followup calendars / 814 events. All 122 followup cases / 919 returned reference records are accounted for: 41 have explicit native-contract differences and one bounded failure has no reference event. Those differences include malformed/noncanonical encodings and **two valid unsigned-32 deltas outside the original signed-32 clock API domain**, not merely malformed inputs. Native admission uses checked five-byte/u32 VLQs, u64 clocks and at most 2,048 distinct physical loop counters; it does not reproduce unsafe overflow or unbounded overlong decoding.

Independent custody reduction checked 81,962 files / 2,670,709,691 bytes, all selected event/input bindings and 2,082 physical mutation-map rows, without a selected mismatch or unavailable artifact. Fifteen historical mutable-path discrepancies are recoverable from exact versions or a hash-exact reconstructed case list; recoverability is not independent execution-time proof. Static reader review found no actionable defect. Original execution, native comparison, audit and review are separate evidence.

This admits the standalone decoder, not CSP scheduling, MIDI voice policy, ADSR, reverb, BGM PCM, device timing or independent hardware parity. Payloads, original/native reference executables and actual event calendars remain private; the RSP/GNU-lightning license boundary is unchanged.

## Native CSP integration and review corrections

`audio_csp.hpp/.cpp` implements real typed sequence clients over the shared catalog/synthesizer: bank/program/key/velocity selection, compact-MIDI scheduling, duration offs, sustain, envelope phases, channel controls, tempo and the shared 44-slot oscillator pool. Typed resources remain outside the value checkpoint. Native admission counts at most 64 live note events plus inbox/published controls; fixed reader lookahead and poll state are separate. This is a deliberate checked native contract, not a claim of identical SDK pool capacity or reproduction of the original stopped-player callback nonreturn at saturation.

Independent planner and reviewer assessments found two concrete defects; additional original execution resolved a third. EOT now retains already-releasing notes, their authored endpoints and oscillator ownership, while retiring nonreleasing sources. Native `stopping` denotes draining, not an inferred original `GetState`. Sequence replacement restores ordinary instrument-derived defaults but preserves CC21 and signed extra-volume. Player-extra FX changes future starts/later explicit channel-FX edits, without immediately retargeting live notes. A private consumer linked against the prior 18-test library reproduced five failing assertions across these three defects; the corrected production code passed all 19 tests under GCC Debug/full LUS, GCC Release and Clang ASan+UBSan.

The effective constructor master `0x7800`, instrument-derived CC7, CC21=120 and effective extra-volume unity were measured separately from GAME bookkeeping. Gain composition, oldest-duplicate explicit off, phase-specific gain controls, tremolo retargeting over remaining attack/release, raw-pitch preservation and the serialized resample ceiling 65534 are implemented. Fading/rising control-estimator arithmetic remains a bounded model; the generic packed-rate counterexample above remains open. The actual native CSP/RSP comparison below is separate from CPU protocol tests. Full wet effects, original AI occupancy/cue timing, complete BGM PCM equality and Windows 11 execution remain unqualified.

Actual V9 native/RSP execution covered all 37 song windows: 31,419 tasks, 18,495 reader requests, 17,742 MIDI events and 13,673 source starts. Eight songs naturally drained; eighteen had bounded loop-bearing prefixes and eleven other bounded nonterminal prefixes. A separate three-client pressure run bound 22 physical filters from 42 logical starts and exercised twenty steals. These are functional coverage and owner-retirement observations, not whole-song or BGM PCM equivalence.

Differential execution of fifty admitted original clock/controller cases across two conservatively retained origin candidates found no mismatch in 348 public tempo observations, but exposed two additional native defects. CSP had passed perceptual public volume directly into linear `Gain15`; composition must finish integer controller/tremolo quantization and then square once at the synthesizer boundary. Explicit Stop must also retarget an already-releasing note to its own 50-ms endpoint, unlike EOT's tail-preservation rule. Both source corrections and consumer-visible command/deadline regressions passed all nineteen tests in three Linux configurations. No failed expected output was rewritten.

The corrected frozen V10b consumer completed **33,755 actual tasks**, all with `SP=0x203`, error zero and no DPC packets, and 162 owner retirements. Public volume 29,536 now produces linear gain 26,622 and left SETVOL 18,707, matching the original rather than the prior 20,754. All four explicit-Stop endpoints match original Stop/Free calls: 946,000 us at the 48,000-us tempo and 5,218,000 us in the 50,001-us case, each under both retained origin candidates. The fifty-case replay has 1,564 exact PCM tasks of 1,636 and unchanged 348 public tempo observations; 72 differing PCM tasks remain evidence, not tolerance-qualified passes. Exact preceding CC21→CC16 history resolves two cold-owner source/callback setup differences, but forty subsequent PCM tasks still differ by at most two sample units in that bounded case. The first residual includes multiple ENV sources; it is not attributed wholesale to packed-rate arithmetic. All 37 song windows ran again for 31,393 tasks; whole-song/BGM PCM equivalence remains open.

The GAME facade keeps a tempo edit with its pending song until binding and rejects tempos below one microsecond per tick. An explicit Stop during a natural sequence tail reaches CSP once, so it shortens the release without restarting it on every retrace.

## Finite SoundPlayer lifecycle implementation

The SoundPlayer now implements the positive finite-decay classes used by 384 of the 400 actual SFX resources, alongside its indefinite class. Authored attack DSP duration remains unpitched; the attack callback is pitch-scaled. Decay and release scale both domains. Zero attack starts decay in the same callback. Controls do not rephase an existing decay endpoint; future release uses the latest pitch. Natural decay completion begins release before Stop/Free, rather than immediately retiring the source. Phase-specific volume controls use the current envelope level without confusing public perceptual volume with squared DSP amplitude.

Thirty-two independently owned original public lifecycles establish these policy facts, including real SFX383, SFX22's decay level 30 and SFX1's zero attack. Later mixed-client portions of the long original capture remain excluded; only its clean prefix and fresh bounded captures contribute admitted cases. Native transactional/lifecycle/command regressions pass under GCC Debug/full LUS, GCC Release and Clang ASan+UBSan. Static finite-policy review found no actionable defect; it ran no gates.

The finite after-replay completed **108,971 actual tasks / 58,137,264 stereo frames** across 544 conservative origin variants, with clean SP completion, 544 retirements, same-slot generation reuse, stale-handle rejection and quiescent resets. All 515 callback-bin-consistent candidates match policy; overall 543 of 544 match. The one inconsistent upper-origin candidate remains disclosed, not silently discarded or established as a native defect. Every predeclared lower-origin candidate matches complete captured PCM: **6,280 of 6,280 task pairs**. All candidates combined have 102,978 exact PCM task pairs of 106,760; 3,782 differences remain. After initial history, the lower candidates match 2,853 ADPCM-history and 2,913 resampler-ten-byte/ENV-history windows. INIT prehistory, additional resampler bytes and command-order differences remain preserved. The unique original raw origin is not proven.

Separate actual Release CLI runs exercised SFX383 at pitch .5, SFX22 at unity and SFX1 at pitch 1.5: 560 tasks / 358,400 stereo frames, all `SP=0x203`, error-free and without DPC packets or audio-device opens. CLI output alone does not expose logical retirement; that proof comes from the after-replay above. Finite zero-time or zero-level decay remains explicitly unsupported because no actual resource or admitted execution establishes those transitions. These results are not full audio, AI scheduling, hardware, Windows 11 or release qualification.

## Static shared wet-network implementation

Original MIT `audio_effects.hpp/.cpp` adds an explicit creation-owned program: direct stereo AUX return or up to sixteen ordered sections over at most 19,200 ring samples. The static network emits signed stereo downmix, shared mono-ring transfers, feedforward/feedback, optional pole books/history, return accumulation and the existing stereo AUX mixers. Zero return gain does not remove feedback or filtering. CPU shadow state owns the cursor and pole initialization; four-plane staging preserves original 160-frame/final-partial effect invocations across client callback fragmentation. Build failure does not publish predicted state. Quiescent reset clears ring/history/staging; source retirement does not erase shared tails.

The frozen V11 implementation passed all **twenty** tests under GCC Debug/full LUS, GCC Release and Clang ASan+UBSan. Independent dataflow and transaction reviewers found no actionable defect; their static review is separate from execution:

| Actual-RSP qualification | Executions | Exercised result |
|---|---:|---|
| Continuous original/native wet-component comparison, four custom6/custom7 impulse/baseline cases | 1,040 | Exact 1,108,864 PCM bytes, 17,739,904 chronological logical ring-write bytes, 61,568,000 outer-boundary ring bytes and 33,280 per-invocation pole-history bytes. Literal graph ordering, books, gains, flags and active full counts match. |
| Public service/Synth/SoundPlayer integration and independent nonzero oracles | 17,741 | 4,320 paired task comparisons: no input, PCM, ring or pole-history differences under real silent-client deadlines 16/32/48, alone/together. Seven quotas, repeated wraps, stop/tails, reset and task/PCM fences; 75 service owners retired. |
| Parent-run independent arithmetic smoke | 29 | Fourteen nonzero exact PCM/ring cases across quotas 16/160/496/512/528/544/1,024, with actual executing/PCM resource-retirement checks. |

All executions completed with `SP=0x203`, error zero and no DPC packets. The parent independently verified 704 delivered files / 379,645,003 bytes without mismatches. Original component reconstruction recovered every initial ring byte, with no unknowns or conflicting task-pre observations: 20,800 bytes for custom6 and 38,400 for custom7. Custom6's nonzero initial tail remains intact; it is not presented as a zero-state impulse response. Its section1 self-overlap covers 64 bytes, with ordered input/output writes checked. Cursor rotation changes physical wrap segmentation, not logical transfers or DSP operation order. Existing per-SAVE capture files describe task-final addressed memory, not intermediate writes; corrected boundary attribution and new actual-RSP transfer tracing establish chronological equality without altering expected bytes.

The original capture's scratch ALVoice storage capacity/type authority remains unestablished. Qualification uses literal coprocessor commands and addressed bytes, not opaque producer fields, natural constructor proof or SDK producer parity. Captured voice-prefix inputs do not establish Nativevoice parity. Custom7 uses the measured 4-physical/6-virtual/2-per-CSP profile, not an inferred successful default22 original profile. The private reference consumer hydrates a broader opaque canonical ROM-main context; CPU bytes remain inert and its full loaded extent is not claimed consumed. Only declared RSP text/data/boot and explicit command-addressed spans are grounded; no SDK producer body/header is translated, linked or interpreted.

Chorus types3/4 are not replaced by static graphs. They, full mixed BGM PCM, original AI occupancy/cue timing, hardware/hearing, Windows 11 and full W12 qualification remain open. At [`ffde8a3562265cd46d841575906378b4b59cbee4`](https://github.com/PhilosophiMoonbeam/35mmIsle/commit/ffde8a3562265cd46d841575906378b4b59cbee4), [workflow 38766587623](https://github.com/PhilosophiMoonbeam/35mmIsle/actions/runs/38766587623) passed all ten jobs, including twenty actual MSVC CTest executables and four CLI helps in the full static-runtime host composition. This subsequent compiler/component evidence remains hosted Server 2022, not Win11/private-ROM/device qualification.

## Native chorus candidate and corrected capture custody

The original native effects implementation now accepts optional per-section chorus parameters. Persistent CPU phase/carry/tap drift and separate RS32 history produce modulated LOAD/RESAMPLE transfers inside the existing shared wet graph. Positive rate with zero depth still executes resampling; zero return gain does not remove its state. Creation bounds phase advance and worst-case aligned DMA/staging geometry. Ordered feedback commits, pole/book separation, aliasing, publication rollback, tail retention and quiescent reset remain explicit. Source review found no new actionable implementation defect; this is not a universal original-producer arithmetic verdict.

Frozen V12 Release and exact-source sanitizer consumers exercised the real shared service with multiple clients, steals, callback fragmentation, wraps, tails and repeated teardown/reset. A separate numerical replay reported 10,500 Original/native component task pairs using 21,000 own actual-RSP executions. Independent acceptance re-executed 300 reference/native pairs: exact bounded PCM, ordered logical transfers, input/ring/pole state and meaningful RS10. Entire task-boundary RS32 equality is not established. These numerical observations remain candidates under the collection limitations below, not clean original-producer qualification.

Capture-admission corrections are binding:

- The earlier seventeen-run recorder inherited whole 8 MiB checkpoints and private emulator AI-prefix collection. Its exclusive public-interface capture claim was withdrawn; sealed evidence remains private and unchanged.
- Subsequent raw/custom captures removed those paths but emitted unused argument registers/stack words regardless of API arity. Their exclusively-public-argument collection claim was rejected. Combined captures also mislabeled ambient `a3` on three-argument `alSynStartVoice`. Hash equality and numerical replay do not cure these scope defects.
- An independent audit verified 775,080 unique files/4,860,995,086 bytes without hash errors and separately exercised the bounded DSP consumer. Emulator-only traces did not cover Xvfb's thirty denied DRM probes; all-process zero-device-attempt claims were withdrawn.
- New signature-bounded collectors fail closed on unknown APIs, read only declared scalar bytes and omit ambient void-return residue, producer-code windows, full-RAM/private-AI paths. Parent-reviewed sources/binaries were hash-bound before launch. The first new raw run completed 2,600 actual RSP tasks but attempted a denied `/dev/udmabuf` open; its device qualification failed, the remaining seven profiles were not launched and no retry occurred. At that earlier stage the typed combined replacement was unlaunched. Strict replacement qualification remains incomplete; subsequent rejected pilot evidence is recorded below.

Arithmetic debt also remains: a fresh canonical counterexample at admitted `depth=50000` produces Original `23356` versus model `23355`; larger rejected depths are structural-only observations. The earlier ordinary `depth=2500`/N16 section-dependent discrepancy remains open, not silently discarded with the capture correction. Those earlier replacement comparisons covered 48/64/80/160-frame outer chunks, not clean 16/32 parity. The later public-output-count experiment below does not identify Original internal N. Strict `>` rather than `>=` at the model's half-period boundary was discriminated, but does not resolve universal producer arithmetic. No fitted constants, tolerance, special-case input or expected-output rewrite is applied. Full chorus, mixed BGM PCM, AI/device and W12 qualification remain open.

## Clean public custom-FX phase-word matrix

A new signature-bounded collector uses authoritative GAME call sites and actual general-heap allocation to supply owned, documented `ALSynConfig` copies and signed custom-effect parameters before real `alInit` entry. It reads only declared scalar fields, not padding, original parameter contents, SGI/Nintendo implementation headers/bodies, private Synth/voice/AI state or RAM checkpoints. Source profiles, settings and progress remain unmodified. Real GAME DMA factory/provider execution, public frame calls, completed RSP tasks, accepted AI buffers, stop/state/deallocation, reload and `alClose` returns are retained; callback closure is limited to tracked public/owned transport.

The genuine private Mesa 26.0.8 Xlib/softpipe renderer disables DRM/udev dependencies at build time and uses client software GL with server GLX disabled. Independent execution verifies an NPOT FBO, two rendered/read-back colors and matching presented X11 pixels. No rendering/result callbacks are fabricated. The complete Original launcher/descendant traces reject every forbidden physical-device, PCI or network attempt; failed earlier EGL/stock-GLX and cursor-theme-closure pilots remain rejected.

| Analysis | Transport-validated Original tasks | Comparable measured frames | Unadmitted entries | Exact phase-projection mismatches |
|---|---:|---:|---:|---:|
| Frozen primary | 3,510 | 640 | 648 | 0 |
| Separate posthoc correction, same cohort | 3,510 | 960 | 0 | 0 |
| Fresh confirmation, corrected parser frozen before collection | 3,510 | 960 | 0 | 0 |

The primary failed because B/C reuse an adjacent saved scratch buffer and can RESAMPLE into scratch `0` rather than `0x140`; its zero mismatch count was not global equality. Independent planner/reviewer assessments produced a two-role, uniquely parsed public dataflow: omitted input LOAD requires the immediately preceding complete final output SAVE's slot/ring-range/byte-count witness; output LOAD remains mandatory. Trials restore all INIT/pole counters. Exact full-count MIX checks, LOAD/SAVE setup lookahead, rounded eight-byte LOAD extents, complete custom spans and whole-vector chorus-candidate uniqueness remain enforced. Public [RSP DMA documentation](https://n64brew.dev/wiki/Reality_Signal_Processor/Interface#SP_DMA_RDLEN) supplies the transfer-alignment contract, not an SDK implementation.

Corrected reducer `855249ecab7f0c40407bbceb07295f32ca758e7714b00c56d081a36fd556efad` is frozen before six new confirmation roots. Its real CLI exits **0**. Every confirmation task has ordered command-fetch/DMA/PCM custody: 2,526 startup/warmup tasks, 960 measured tasks and 24 drain tasks. All 984 measured-driver graphs and twelve actual measured-driver closures are admitted; 786 protected execution inputs remain unchanged, with zero forbidden-access, trace or inventory errors. The failed primary, successful posthoc analysis, all permits/attempts and full calendar/stimulus bindings remain distinct.

The owned Native witness separately executes 960 real RSP tasks with complete PCM copy/release and context retirement; it is previously inspected evidence, not a new Native holdout. Under Fs 32,000/30,000 and alternating 496/512-frame requests, all 3,840 measured RESAMPLE phase observations match exactly: ordered outer index, public output count, pitch word, flags and command word0. Observed public output blocks comprise 2,880 of 160 samples, 480 of 16 and 480 of 32. Five bounded Original relations—section indices 0/1/9, input/output offset, FB/FF and pole changes—each admit 160 frame comparisons with equal verified fixture/selected-player semantics.

This is not complete-command or PCM-producer equality: scratch roles differ, Native uses an owned zero-ADPCM loop, and Original uses an owned RAW16 impulse. INIT is partly an admission condition. No hidden phase/N/consumption, universal waveform independence, natural GAME chorus, mixed-BGM/AI timing, hardware/hearing or Windows 11 qualification follows. No production arithmetic or expected numerical word is changed. The earlier depth-50,000 debt remains outside this cohort. Private qualification manifest SHA-256 is `61b99d040c0074612399e89fce97d2fda050d90aa2306378b07b59a3f36b631f`; confirmation reduction SHA-256 is `d667358b33569ea712f3c58b2b71412e267b1847af59547a48e22bf7440c10d9`. ROMs and derived payloads remain private.


## Historical capture-replay required-work qualification

The initial host fixed required-work slot was independent of its two optional visual contexts. Typed owner/epoch/serial tokens qualified publication, CPU borrowing and retirement. Closing woke capacity/result waits before C joins; executing GPU work and borrowed CPU memory were not declared ceased by cancellation. Main released its actual mapped backend lease between retirement acknowledgement and capacity reuse. Producer-owned captures survived early-close and remained live until final renderer/cache/backend teardown. The subsequent cutover removes those retained captures and adds exclusive actual-memory CPU preparation.

The former `CanonicalCaptureExecutor` kept one Vulkan context/device/processor on its creating main thread. Its memory lease exposed actual word-swapped RDRAM and hidden spans, not a copied image. It validated its bounded packet contract before mutation, waited for real processor idle and `vkDeviceWaitIdle`, checked maps/guards and poisoned failed backends. Frame-context advance recycled Granite command pools after the previous CPU lease was released. This was persistent execution ownership, **not persistent canonical GAME memory**: each capture initialized RDRAM/hidden memory. The class/API/target and replay route have since been removed, not retained as compatibility aliases.

The actual Linux host smoke deliberately retained both visual leases while the original C owner reached its blocked draw-context boundary. Two genuine ROM-bound RSP matrix executions produced stable retained captures. Main performed 64 real canonical executions; the native owner checked six independently authored triangle/color samples, untouched/hidden guards and repeated color/hidden identity, then acknowledged 64 CPU borrows. Main retired all 64 actual backend leases. Three C updates, two visual admissions/retirements and zero visual submissions were observed; the required channel was quiescent before backend destruction, followed by asset/thread release. The earlier run failed its CPU predicate because two selected pixel centers lay outside the authored partial triangle; source-derived matrix/vertex analysis selected interior centers without learning expected colors from raster output. That failed run is retained and exercised failed CPU acknowledgement plus ordered teardown.

Private evidence manifest SHA-256 is `029b5bac02f6e3b8367be4d537e2341d6eab394598d442bd7eaa9180a6ad93b4`. The distinct transport uses [Mesa 26.0.8](https://docs.mesa3d.org/relnotes/26.0.8.html), upstream commit `60e95b787857afbc9a00b693b91c0d9c8923a430`, with a reviewed private six-file patch: disable optional llvmpipe udmabuf export, skip global DRM enumeration under explicit software selection and directly select surfaceless CPU swrast. GBM/GLX/WSI platforms are disabled; real LLVMpipe OpenGL and Lavapipe Vulkan remain. Thirty-four distribution packages were extracted privately without system installation. Actual SDL2 offscreen EGL produced all 4,096 specified RGBA8 pixels exactly. Whole-launcher/descendant traces of that execution and the failed/passing native SDL3/Vulkan runs recorded zero `/dev/dri`, `/dev/input`, `/dev/snd` or `/dev/udmabuf` attempts and zero access denials. The generic EGL force-software warning and successful-compute compilation stalls remain recorded; stdin `/dev/null` terminal-query failures are not a physical-device claim. Old denied captures remain failures, unchanged; no new Original collection is admitted by this transport proof.

GCC Release, full-LUS GCC Debug and Clang ASan+UBSan each passed all twenty-two CPU tests; five actual Linux CLI helps also passed. [Commit `1618ed7`](https://github.com/PhilosophiMoonbeam/35mmIsle/commit/1618ed71dee53815edcdffbf0fa0c39af6043bb1) passed all ten hosted jobs in [run 38796577921](https://github.com/PhilosophiMoonbeam/35mmIsle/actions/runs/38796577921). Its Windows Server 2022/MSVC 19.44.35229.0 x64 static-runtime build includes LUS, audio, RSP, canonical RDP and the native engine; all twenty-two CPU tests and five CLI helps passed with SDK 10.0.26100.0. This compiles/links the integrated feedback path but does not execute its ROM/graphics/audio path on Windows. The diagnostic is not a C GAME photo consumer or continuation wait, native scene boot, photo fidelity, physical timing/device/hearing proof, Windows 11 runtime or release admission. Genuine scoring still needs writable persistent canonical memory, real photo/world/model reconstruction, pointer/resource relocation, admitted depth/texture-copy commands and original wide/narrow continuation semantics.

## Controlled RAW16 resource-to-voice dependency qualification

A new controlled public-interface mechanism allocates **65,728 actual GAME general-heap bytes** for six immutable RAW16 resources and an owned MIPS DMA factory/provider. Preparation occurs at audio frame 160, after the observed general-heap initialization and before the first observed sound allocation. Genuine GAME reverb 0/1 calls request the existing GAME-managed stop/drain/close/reinitialization transaction; no second concurrent driver, private SDK field write, fabricated callback or forced return is used. The second actual SDK initialization consumes the owned public DMA factory input; owned requests return actual initialized RAM, while unchanged GAME requests naturally forward to the Original GAME provider with opaque state treated only as an equality label.

The fresh collector exits normally after 29.461 s with protected inputs unchanged, no forbidden endpoint/network call, **8,746 actual public entries/matched returns**, zero pending calls and 353 real tasks. Independent byte reduction verifies all 68,355 DMA rows/14,939,128 bytes, fetched commands and ordered last-write PCM. Actual owned write-watch preflight, six physical resource guards, all SP-write exclusions and terminal byte readbacks pass. The protocol preserves fixed query frames 300/308/316/324/332/340 and terminal 354.

Exact physical LOAD rows can extend beyond a returned request into already initialized logical payload. The strict consumer partitions each byte into time-qualified exact request coverage or explicit initialization-only read-ahead; a provider return is never a RAM write. Later requests never retroactively cover earlier reads. The first 40-byte LOAD splits 32/8 across two actual requests; the final 24-byte LOAD splits 16 request-covered bytes plus 8 nonzero initialized payload bytes with no fabricated provider ID.

Actual public descriptor returns must precede the matched builder return and task begin. Observation IDs are checked against exact pointer/bytes/lifetime and actual invocation labels; episode descriptors come from that invocation's own actual observations. Every surviving prior start or returned-Free episode remains a competitor. Each claimed ENV association requires valid ordered resource/LOAD/resample/state/PCM dependencies and one exact `(synth, voice, start-invocation)` episode at initialization and current use.

| Controlled query | Scoped resource/voice-associated ENV records |
|---|---:|
| 0 | 21 |
| 1 | 18 |
| 2 | 18 |
| 3 | 19 |
| 4 | 6 |
| 5 | 6 |

All six actual analyses pass that scoped association. Multiple ordered INIT commands can belong to the same resource/start episode; their multiplicity does not identify which gain call was consumed. Gain-call consumption, gain-effective sample intervals, internal N, SETBUFF-as-N and arithmetic remain **unproven**. The explicit result class is `resource_voice_associated_gain_unresolved`, not a numerical synthesis oracle or full gain-attributed group.

Complete reachable ordered DAGs are streamed once per node to hashed sidecars with explicit PCM-position roots. Independent bounded-memory verification checks every node ID, ordered-parent reference, root, count, byte length and SHA-256; no duplicate or dangling ID is present. Seventeen explicitly synthetic interval probes and five explicitly synthetic in-memory probes against the actual consumer reject malformed coverage/hash/identity/root ordering without changing collected evidence. An earlier analysis exceeded its intentional 8-GiB address-space cap; streaming removes duplicate graph materialization and all six fresh analyses finish below the unchanged cap, without truncating evidence or raising the limit.

Private resource/voice qualification SHA-256: `46272c4aafd9fe6068fab43d7f21a11e4a5b9b7d805f3bb006905d2ee253ecf9`. The extra heap, authored RAW16 inputs and public restart are controlled perturbations, not a natural-gameplay, frozen-ADPCM, hardware, physical-audio-device or arithmetic qualification.

## Controlled public-gain argument influence

Using the preceding controlled fixture, four fresh lifetimes select one actually entered `alSynSetVol` invocation at frame 332 for owned resource 4/voice 34/synth 11. The baseline and independent repeat perform no argument write. Each intervention changes only one effective public argument before genuine callee execution; actual entry readback and architectural PC/SP return are required. All four collections exit normally with protected inputs unchanged, no forbidden endpoint/network call, zero pending calls, 353 real tasks and 8,746 actual public entries/matched returns each.

| Case | Public target | Public time, µs | Left target word | Left packed rate | Right packed rate | Changed Acmd words | Changed declared mixed-PCM bytes |
|---|---:|---:|---:|---:|---:|---:|---:|
| Baseline/repeat | 8128 | 8000 | 2015 | 83085 | 65660 | 0 | 0 |
| Target-half | 4064 | 8000 | 503 | 79563 | 65660 | 4 | 716 |
| Time-double | 8128 | 16000 | 2015 | 73790 | 65598 | 2 | 676 |

The word columns describe the first actual initialized ENV: both initial current words are 1 and the right target is 0. “Target-half” describes the public argument, not half-amplitude PCM. Both interventions change only frames 332–333. All task geometry, commands and PCM match across the two baselines; every completed task before 332, normalized pre-intervention API history, resource observations and all nonselected typed controls—including later gain/Stop/Free calls—remain exact across variants.

The existing Native implementation is pinned to published `be7f372` before these collections. Its numerical predictions are saved before either changed case launches; compiled unchanged duration/rate helpers and the existing perceived-volume/channel policy match all 24 first-ENV public current/target/rate fields across the four collections. This is agreement with predeclared Native helper predictions, **not** a full Native command-producer or PCM comparison.

Competing planner/reviewer assessments identify three fail-open report/interpretation gates in the initial private comparator. That protected source remains unchanged; a separate v2 consumer requires selected command and PCM support on **both** sides, actual admitted builder-return cutoffs, matching unique current/initialization StartVoice episodes, and support confined to admitted output tasks 332–339. It independently reexecutes byte/public admission and checks complete hashed DAG closure and actual command identities. Semantic ancestry remains the source-identified fresh v6 reduction, not a second semantic reduction by the comparator.

Two fail-closed CLI probes and seven explicitly synthetic report/interpretation probe records validate the corrections without changing closed observations. They reproduce legacy acceptance of a missing candidate and one-sided command/PCM support, then observe rejection or unresolved classification in v2.

Private qualification SHA-256: `1d2bcd10cdd19d78d287d1c5ba908418a93b0cc6b91547b3f2b422001db15893`. This establishes bounded controlled public-input influence. Original gain-consumption identity, gain-effective interval, internal N, SETBUFF-as-N, isolated-voice PCM, arithmetic, hardware, natural-trajectory and full Native synthesis parity remain **unproven**. The extra heap/public restart remain controlled perturbations; the frozen earlier corpus is not requalified.

### Held-out long-duration retarget compatibility

A separate four-lifetime experiment retains the same actual public call and target while testing longer public durations. Before **any** new collection, strict-compiled unchanged Native helpers, their eleven-file project-source/header closure, immutable coefficient table and three pairwise-distinct two-case prediction vectors are sealed. Only GPR7—the documented public time argument—is changed in the two variants; fresh baseline/repeat perform no argument writes.

| Public duration, µs | Actual subsequent left-current word | Native output-clock model | Native source-clock model | Unconditional previous-target model |
|---|---:|---:|---:|---:|
| 32000 | 44 | 44 | 6 | 2015 |
| 64000 | 6 | 6 | 2 | 2015 |

The output-clock model uses the observed 512-output-frame separation between two initialized ENV placements; the competing source-clock model uses 256 samples at public pitch 0.5. Native duration-policy counts 1024/2048 remain explicit model assumptions, not observed Original internal variables. Exact agreement across both held-out cases establishes compatibility only with the named predeclared Native policy; no model, interval or rounding rule is adjusted after collection.

All four lifetimes exit normally: 1,412 real RSP tasks total, 8,746 public entries/matched returns per case, closed resource/factory/heap guards, unchanged protected inputs and no forbidden endpoints. Fresh byte/public admissions and complete-prefix query-4 DAGs run serially under the unchanged 8 GiB address-space bound. The comparison preserves exact baseline-repeat output, first-INIT words, all six ENV geometries, actual builder cutoffs/full histories, later gain/Stop/Free calls and both-side command/declared-PCM support. Eight synthetic negatives reject wrong geometry, unmatched or one-case-only models, duplicate vectors, prediction tampering and one-sided support; multiple-match defense reports nondiscrimination.

Private qualification SHA-256: `0084690f1c0bdd391c9b7a29f115f45646d04f4642e1156a451184bc0bfa5e23`. A CLI-only preflight rejection is retained before the corrected prediction-only invocation; no observations or expectations change. Original gain-consumption identity, effective interval, internal N, arithmetic, isolated Original PCM, hardware and natural-trajectory claims remain false. The earlier one-bit packed-rate discrepancy is not resolved by this bounded compatibility result.


## Native GAME sound admission and descriptor-volume corrections

Competing exact-source assessments identify two Native service discrepancies against canonical GAME `src/sys/audio.c:1289–1316,1359–1374`. Missing sound IDs previously returned `invalid_parameter`, allowing scene services to retain a failure instead of the ordinary `-1` result. They now preserve source idle-counter aging and return successful execution with slot `-1`; malformed parameters still fail. Volume changes before descriptor allocation no longer rewrite a queued sound's starting parameters. Descriptor-backed controls and replacement handling are retained.

New deterministic regressions reproduce three failures before correction: ordinary absence, saturating idle-aging/steal precedence, and pending-start command equivalence. The corrected complete Linux debug suite passes **59/59** tests. These CPU-contract fixtures make no DSP or generated-PCM claim.

A separate private scenario executes the actual Native GAME session, lawful ROM assets and real RSP machine through a checked retained-PCM consumer. Each of the three cases runs before and after correction: 150 actual tasks and 160,224 signed16 components per case, **900 actual tasks total**, checked SP `0x203`/no-DPC terminals, complete voice/task/PCM drain and actual RSP borrower destruction.

| Control versus same-version baseline | Before: changed signed16 components | After: changed signed16 components |
|---|---:|---:|
| Zero volume before descriptor allocation | 105370 | 0 |
| Zero volume after descriptor binding | 104476 | 104476 |

Every actual missing-ID call changes from error 7/slot `-1` to success/slot `-1`. Baseline PCM and the already-bound-control PCM are each byte-exact before/after: the fix does not suppress valid bound controls or change their existing synthesis. The production Linux Runtime is rebuilt. Strict support gates initially reject stale fingerprints; six reviewed support/dependent manifest identities are refreshed without weakening validation, source pins, definition coverage or generators. The private build hook is removed after execution.

The same source inventory confirms the existing current-course/selected-course/unlocked-course distinction, registered-report tutorial threshold, imported OM ramp calendars and asynchronous yield/join/collect ownership protocol. Narrow GAME declarations and `auThreadMain:1055–1064` establish the existing BGM timer decrement and float add/clamp/truncation stages without SDK producer or layout inspection; surrounding complete audio-task publication order remains unclaimed.

Private correction qualification SHA-256: `504f371ec485f5bd324bfda37e5afd109fadf2e15b50f2b6afce30fa0403aea4`; source-inventory SHA-256: `e20dd121dea3fdebae896fcb6f717401d85f803c6f1aae54e6219c251859b1fb`. Exact before/after executables, source and retained PCM remain private. This qualifies two Native GAME API boundaries, not complete Original synthesis/arithmetic, all SDK-state eligibility or parameter domains, physical playback/hardware, Windows 11 gameplay or a newly completed campaign.

### Adjacent descriptor controls and persistent reverb

Canonical GAME `audio.c:1376–1416,1429–1434,1584–1608` establishes two additional corrections. Per-sound pan, pitch and reverb forward clamped descriptor controls without overwriting GAME start parameters; priority changes do not update steal precedence before descriptor allocation. Native now preserves those boundaries. Existing validation, bound controls and global-reverb clamping remain unchanged.

Four additional producer regressions fail before correction and pass afterward: ignored unbound pan/pitch/reverb and equal-priority queued-slot stealing after an unbound priority request. The complete Linux debug suite passes **59/59**. Separate before/after actual Native/RSP executions cover nine cases each, **3,060 tasks total**, retained PCM and complete borrower retirement.

| Scenario versus same-version baseline | Before: changed shared signed16 components | After: changed shared signed16 components |
|---|---:|---:|
| Pan before descriptor allocation | 94831 | 0 |
| Pitch before descriptor allocation | 150792 | 0 |
| Reverb before descriptor allocation | 146001 | 0 |
| Bound transient reverb followed by persistent-global reset | 145317 | 0 |

The incorrect pre-binding pitch also produces 128,000 extra signed16 components; corrected output has the baseline extent. Ordinary bound pan, pitch and reverb remain effective and each is byte-exact against its own before-fix output. Baseline and global-reset-only output are also preserved. The reset case proves that a transient descriptor reverb setting no longer contaminates later composition from GAME start parameters.

Private qualification SHA-256: `29a5c746b3aa7ee44b4de449255847b210a0f51b6f543b47e497562a8891b5ec`. Original producer arithmetic, complete SDK-state eligibility, physical playback and Windows 11 gameplay remain unqualified. Intermediate commit `439a194` passes all ten hosted jobs but is not the final preview source for this additional correction family.

### Independent Native gain-calendar execution

Competing assessments distinguish directly testable Native scheduling from unobservable Original internal arithmetic. A separately authored binary32/packing predictor is sealed before executing four Native public `Synth` calendars: baseline, exact repeat, interruption and delayed onset. An initial RAW16 fixture is rejected by the existing public `unsupported_wave` boundary before any task; its failed evidence remains immutable. A new supported, entirely authored ADPCM fixture is preregistered separately, without changing production waveform support or gain math.

All **28 actual RSP tasks / 3,584 stereo output frames** complete and retire. Public gain INIT tuples and continuation spans match the independent predictions: baseline/repeat INIT at frames 0/64, interruption at 0/64/192, delayed onset at 0/80. Baseline/repeat commands and completed PCM are exact. Causal prefixes, actual post-control changes, silent stop windows and complete descriptor/physical-voice/task/PCM/RSP retirement pass. Separately labelled synthetic wrong-onset, missing-successor, wrong-current-origin and task-mapping records are rejected.

Nominal CPU deadlines 320/336 and interrupted successor deadline 224 are metadata, not extra INIT commands or assumed RSP amplitude snaps. One initial comparator invocation rejects an incorrect capture-directory path; only that path is corrected, with predictions unchanged and the rejection retained. Qualification SHA-256: `7553819707c8da9b5a4c4d80d3546462143535ac330c94ca88bfcfa414282eef`. This admits the bounded **Native public-control → producer-command → real completed output** contract, not Original gain-consumption identity, effective interval, internal N, arithmetic or hardware parity.

## Preview 5: descriptor-control portable products

[Preview 5](https://github.com/PhilosophiMoonbeam/35mmIsle/releases/tag/v0.1.0-preview.5) fixes the GAME sound boundaries above. Its immutable source is `8d0c11cfd84afb13de245df808bdb25f6a295598`; [hosted run 39792034677](https://github.com/PhilosophiMoonbeam/35mmIsle/actions/runs/39792034677) has ten terminal successful Linux/MSVC jobs. An initially inconsistent completed-workflow/in-progress-last-job response is retained; a final no-cache job query establishes all ten terminal results before publication. CLI ZIP extraction rejects raw `archive:false` TGZ transport; authenticated API download preserves the actual raw archives and verifies their hosted sizes/digests.

| Public Runtime archive | Bytes | SHA-256 |
|---|---:|---|
| Linux x64 | 9881758 | `649da3dc4c213cb2db5dc8285989a9db7cc3cdba837140a8596008d3e7e926e1` |
| Windows x64 | 5372795 | `e6a4c54986ea1d0daed51980ace839078f2277ca6cf7d6aa22949d3139f59d7a` |

Both archives pass unique safe-path, asset-exclusion, required license/notice/shader and executable-architecture checks; downloaded Linux help exits 0. The exact Linux ELF is `e5e0119a9b4f08cf90cf62815d75e18cd8d73b0e049293810c3aa3e79c30df76`; Windows AMD64 PE is `2a4b381e148237136abc12fdeff64b2e6bb544528ddca2079db19f0c16e46c9b`. Independent download of the public release assets passes both published checksums.

Actual ordinary XTest keyboard input on the downloaded Linux product reaches Title/Continue/Oak, course selection and B return, Album cover/grid, retained Pidgey enlargement and Check, B return through grid/cover/Oak, acknowledged Save, and settled Title. Normal WM close exits 0 after 451.72 seconds; no forced cleanup, errors or protected-input mutation. A second actual process loads the entire newly saved pair, reaches Oak/Album and the retained Pidgey photograph, then closes normally with exit 0. Both 127,780-byte saved members transfer byte-exact; the inherited source pair remains unchanged. No field editing, profile merging, Source-state writing or callback injection occurs.

Private portable qualification SHA-256: `0f501668f79655b9f322f66fa15da189fc0e9fc914621ade0f26a90c6587028f`. This is an inherited-earned-profile packaged UI/Save/cold-continuity qualification, not newly captured/scored photographs or a fresh campaign. Software graphics and SDL dummy audio do not qualify physical devices; Windows Server 2022 MSVC build/package evidence does not qualify Windows 11 gameplay. Previous releases and campaign cohorts remain immutable.

### Natural Gallery arrangement, Save and cold replay

A separate ordinary-keyboard cohort on the exact preview-5 ELF selects the real Title Gallery item, acknowledges both Original instruction pages, opens the four-image grid and enlarges Pidgey. A advances to an actual reconstructed Pikachu photograph; B restores the grid. Ordinary Arrange inputs swap the first two records, then actual Gallery Save returns to Title. Normal WM close exits 0 without forced cleanup, errors or protected-input mutation.

A second process cold-loads the complete saved pair. Both the swapped thumbnails and the first enlarged **Pikachu record** persist, distinguishing durable photo ordering from a thumbnail-only change. Normal WM close during that replay also exits 0. Both 127,780-byte saved members transfer exactly; the genuinely earned inherited source pair is unchanged. The UI distinguishes 51 seen Pokémon species/99,200 Report points from 55 Report pictures; these are not interchangeable counts.

The two retained Pikachu full-screen captures are **not pixel-exact**: 1,388 RGB pixels differ, of which 1,384 lie in the lower overlay region and four above it. No cause or Original/hardware pixel parity is inferred. Qualification SHA-256: `8288d50ead8f5566fb10db3a32b4a409fcf15700ccb9440f962fa0cbc92cc3f5`. This closes the concrete natural Gallery ownership/edit/Save/cold path, not dormant End24/Credits20 routes, Windows 11 gameplay or the separately running fresh campaign.







