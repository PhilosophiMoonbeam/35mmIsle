# Dedicated GAME owner and product retirement

Dedicated GAME ownership, product retirement, and the recorded qualification boundaries.

[Admission index](../ADMISSION.md) · [Project README](../../../README.md)

- [Native product dedicated GAME owner](#native-product-dedicated-game-owner)
- [Current source-build audio and desktop checks](#current-source-build-audio-and-desktop-checks)
- [Actual initial product exercise](#actual-initial-product-exercise)
- [Reviewed product keyboard and active-scoring retirement](#reviewed-product-keyboard-and-active-scoring-retirement)
- [Exact-head cross-platform CI](#exact-head-cross-platform-ci)
- [Optimized product Save and independent cold Report](#optimized-product-save-and-independent-cold-report)
- [Dedicated-owner Station reset and disconnect](#dedicated-owner-station-reset-and-disconnect)
- [Final direct Driver exercise](#final-direct-driver-exercise)
- [Whole-product private relink closure](#whole-product-private-relink-closure)
- [Cross-collection initial thread stops](#cross-collection-initial-thread-stops)
- [Direct product, failure and installed Runtime qualification](#direct-product-failure-and-installed-runtime-qualification)
- [Older empty-root campaign remains rejected](#older-empty-root-campaign-remains-rejected)
- [Passive shipping terminal evidence](#passive-shipping-terminal-evidence)
- [Completed development campaign](#completed-development-campaign)

## Native product dedicated GAME owner

`game_owner::Owner` constructs the actual State/Runtime/Manager, continuation,
graphics, Input, Station, GTL, Progress and audio ownership tree on one
persistent ordinary GAME thread. Main owns SDL/LUS creation and shutdown,
video and presentation, host input acquisition, and host-side Station actions
and feedback. GAME retains the logical Input and Station users. Main opens the
SDL playback stream before starting GAME; GAME is its single serialized
borrower, and returns that capability before the join completes. Main closes
the stream only after the join. Each actual audio consumer retains a GAME
audio `Driver`, not a mixed-lifecycle `Host::audio()` producer.

The product uses existing fixed SPSC Input transfers and one retained
asynchronous display offer/acknowledgment. A display acknowledgment ends
main's pixel access; GAME performs the existing FrameToken/Station release.
Historically the product also used a bounded synchronous main rendezvous for
every PCM endpoint operation, retaining accepted RPC arguments through reply
even during stop. PCM inspection, submission and drain now run on GAME
without servicing that rendezvous on main. No mutex spans SDL work, GAME
execution or join. Nested native waits use the same Progress policy and
returning native service, never another OM update.

Reset keeps the same GAME thread, Input Service and Station. Main collects F9;
only outer GAME code consumes reset/disconnect after Source/native leaves
return. Input cancellation settles both transfer directions before reentry.
GAME executes the real silent RSP bootstrap before Progress starts its wall
clock, then retains the PCM until genuine retraces arrive. The transport uses
bounded startup preroll of roughly one playback-device period; it does not
change Source VI, Session, guest AI, or control policy. Retirement stops new
source requests, completes release and tail tasks, flushes and polls the stream
drain, then retires the Driver before main closes SDL. Native users retire
before Driver/RSP/RAM. Stream drain does not measure DAC timing.

### Current source-build audio and desktop checks

- The complete Clang ASan/UBSan CPU CTest suite passed **65/65**. The private
  `audio-owner` component, run with corrected Mesa and leak detection enabled,
  accepted **22,288** SDL dummy frames through drain and observed **1,405
  non-silent frames** from the actual title cue (song `0x19`) before stop,
  with no platform service on main while GAME ran.
  A separate rendered ASan experiment using the topology-only Mesa correction
  reported **112 bytes** in `libgallium` (`bd_35mmIsle-b3o`). With the additional
  executable-arena fix, the private-provider `native2-music` case restored
  song 6, accepted **640** frames after synthesis, and retired the native,
  Input, RSP, SDL and Host owners. The process exited 0 with unsuppressed
  ASan/UBSan/LSan and loader-confirmed provider finalization
  (`bd_35mmIsle-mda.7.7`); this was not a full-course or physical-device check.
- The private catalog run executed **4,742 actual RSP tasks** across all
  **37** entries: 36 playable songs produced nonzero PCM; authored quiet
  Cave song `0x16` stayed silent even though physical notes were scheduled.
- The focused stock GNU `native2-music` run observed Volcano song **6**
  register at the first actual positive movement update (**303**), Player
  restore it at update **304**, another **640 frames**, and actual complete,
  orderly retirement. It did not exercise an entire course, the post-course
  path, or Save.
- The source-built stock GNU product passed the F11, CLI fullscreen and
  restart checks on Xvfb with Openbox. At **1280×720** fullscreen, actual pixels
  showed **160 px** black bars on each side. The **1000×482** and **500×608**
  restored windows showed their actual 4:3 bars. Five ordinary closes exited
  **0**. A private **48 kHz** Pulse monitor contained nonzero samples in
  sampled intervals before fullscreen, in fullscreen and after return to
  windowed mode. Those intervals cannot establish dropout-free playback,
  scene identity, physical hearing or DAC timing.

See [private probe commands](../PROBES.md#private-game-audio-catalog-title-and-volcano).
These local checks do not establish numeric or physical Original parity or
current Windows gameplay. The source build does not replace published
Runtime preview 9.

### Actual initial product exercise

Private executable
`a0017bd28a18f034fded9afc9c46fd3816b3780b22d9c10fa4465898320a4b59`
ran on its own X11 display with the unchanged inherited UI-earned pair.
Actual pixels show Nintendo64 logo, animated Intro, Title menu, ordinary
Space/Start and X/A cold Continue, then Oak dialogue. Real `WM_DELETE_WINDOW`
at the visible Oak surface returned exit 0: the program accepted actual audio
drain and creator-owned retirement before Host closure.

The prospective 86-image custody receipt admits the run, retires its complete
owned tree and retained FDs, reaches `ECHILD` with empty task/wait ledgers,
uses no supervisor `SIGKILL`, and preserves all ten immutable protected inputs.
Receipt:
`78b769fed0cbf31a3ca472c312d22fdc7934006ca9fc255c13387941a3aaaed6`.
Product-owned profile copies are separately recorded mutable outputs; the
inherited source pair is immutable.

Public kernel metadata distinguishes main from named GAME tasks, but child
threads inherit the creator's name: names alone do not identify a unique owner.
An earlier real Return key event was mislabeled Start in descriptive metadata;
the original record and correction are retained. Only documented Space/Start
and X/A responses are qualified. No Source/private-state observation supplied
input or completion.

This initial worktree binary has no prospective full-source build seal.
The reviewed successor is captured separately: 936 own-project inputs remain
unchanged before/after the full default and four ROM-consumer builds, followed
by all 61 CPU CTests passing in 8.39 seconds. Its source archive is
`990c7e1613d6107f210bc87690912335cf61b44f652373b3dbe90f82979e354a`;
the product is
`1d6eccbdf25512cb81f62f36c5a4eba979dd05eb6ee1fc60788f30ff00f40d8d`
and direct component consumer is
`214f63c10155b4e846794776659a5768330931b1a04f4c5f444ef5491d625529`.
This captures own source, not compiler/third-party/generated-GAME closure.
An earlier compile-only failure remains recorded: restoring the required
`ReplayNativeProgress` complete-type header corrected it without changing
Original bodies, input, timing, execution budgets or expected outputs.

Photo/scoring native waits, reset, fault-matrix, new Windows builds and runtime,
W04 Original pacing and full fresh campaign are not qualified by the initial
Boot-to-Oak exercise. Its LLVM llvmpipe/dummy-PCM scope remains explicit.

### Reviewed product keyboard and active-scoring retirement

The reviewed `1d6ecc` product ran independently on an exclusive X11 display
from the unchanged, inherited UI-earned pair. Actual keyboard input reached
Boot, Title, cold Continue, Oak, Beach and three successful exposures
(`60 → 59 → 58 → 57`). Additional shutter presses that did not decrement film
are retained, not credited as photographs. After ordinary photography,
Start exposed Continue/Quit Course/Retry; Quit Course returned to Camera Check.
The initial missed Starts did not establish live tutorial state or a renderer
defect. Static input/tutorial/transition guards remain candidate explanations;
the visible choices qualify the working path, not a causal diagnosis.

Camera Check displayed three actual Pidgey thumbnails and 3,470 points.
Ordinary Oak marking, photo confirmation and submission reached live
old/new-photo evaluation: current size 240, pose 1,000 and total 1,240;
the off-center technique response and following same-Pokémon category appeared.
This is evaluation-path coverage, not completed final grading, report-photo
selection, Save or cold reload. An earlier interactive description misread
the size as 290; the retained clear pixels and qualification correct it to 240.

An identity-bound ordinary `WM_DELETE_WINDOW` during active evaluation returned
exit 0 before the unchanged external deadline. All 86 runtime images were
sealed; the owned tree and retained FDs retired, control EOF and `ECHILD` were
observed, wait/task ledgers were empty, and no supervisor `SIGKILL` was used.
All 14 immutable protected inputs remain byte-identical; 219 artifacts were
stream-hashed. Receipt:
`e7a9f73ff37e9274d4d8e5adf4433a8ed063ed3456db1b159af5c79c96e1d90a`.
Bounded qualification:
`bf164b5f295c14fca33cccbbdee6433ede0e102245e2e8a806eb59d4934a4864`.

The preceding deeper cohort exceeded its 3,300-second external deadline:
exit -9, supervisor `SIGKILL`, custody rejected. Its partial observations
remain diagnostic only; they are not merged into this accepted run.
Neither run used Source/private-state observations, forced selectors,
instruction changes, profile/RNG edits or authored photographs. This remains
Debug/software-CPU rendering, llvmpipe, dummy PCM and ordinary keyboard scope,
not Original pacing, hearing, physical GPU/controller or Windows 11 evidence.

### Exact-head cross-platform CI

[Run 40062874346](https://github.com/PhilosophiMoonbeam/35mmIsle/actions/runs/40062874346)
passed all ten Linux and MSVC jobs at
`62e7963004de3eb1114321ae345b1c920365a8c9`: actual product/LUS/audio/RSP/RDP,
31 native consumers, post-course interfaces, CPU checks, private replacement
relink and portable packaging checks. Hosted MSVC builds and synthetic
execution do not qualify a Windows 11 ROM run.

### Optimized product Save and independent cold Report

The same frozen 936-input source archive produced an optimized GCC 15.2
Linux executable without changing gameplay, execution budgets or pacing policy:
`840a150a7820d4c8a2cd9d572123e49d3cd7b1b34a388f7b50a0c044c5d1d6ab`.
Default targets, four ROM consumers, all 61 Release CPU checks and actual
product help passed. The archive does not seal compiler, third-party or
generated-GAME build inputs.

Ordinary keyboard photography produced three Pidgey thumbnails and the
4,600-point Camera Check summary. The third photograph was marked and submitted.
Ordinary B advanced the real evaluation without authoring a result:
size 290, pose 750, technique ×2 and companion bonus 60 yielded 2,140.
The actual Report-choice UI selected that new photograph. Oak's evaluation
total became 740,000; return to Oak, Save/Yes and Keep Going/No reached the
Title transition. The real journal changed one bank; neither bank was edited
by the controller.

A separate process received an exact whole-file copy of that completed,
UI-produced pair—not a fresh-game profile or an authored checkpoint.
Boot/Title/Continue, Oak's Report menu and the Report table showed the persisted
total and Pidgey score. The actual Report viewer then displayed the same
captured Beach photograph, credited to Todd, with 2,140 points.

| Actual run | Runtime images | Unchanged protected inputs | Native exit |
|---|---:|---:|---:|
| Photograph → grade → Report choice → Save | 86 | 16 | 0 |
| Independent cold Continue → saved Report/photo | 86 | 19 | 0 |

Both custody receipts admit normal `WM_DELETE_WINDOW` retirement: `ECHILD`,
empty wait/task ledgers, closed retained FDs, control EOF and no supervisor
`SIGKILL`. All 325 recorded artifacts were byte-hashed.
Save-run receipt:
`d3a1f2327a7231b1f55b9c8d2e8d121d8856c7344ca3dbfc03067b5025f2f5ba`.
Cold-run receipt:
`9896e2fcca61ad7b91a9d48f0d618e90fd4716518b6bd0040dfdceb1b5e01d31`.
Joint bounded qualification:
`db5b5bbd75d4c94dd99c4dc2f6bfdb70f872f0564bfc8de1dd981b3c878cf661`.

This closes the optimized Linux core-photo/Save/cold-Report exercise, not a
fresh full campaign, F9/fault matrix, Root24/Credits20 producer, Original pacing,
hearing, physical GPU/controller, Windows 11 runtime or redistribution gate.
The real runs remain software CPU Vulkan, llvmpipe, dummy PCM and ordinary
keyboard under intrusive custody.

### Dedicated-owner Station reset and disconnect

The same optimized executable completed ordinary Title/Gallery interaction,
real F9 attachment, Print and the visible Save path. The genuine diagnostic
rendered the four UI-arranged photographs through all sixteen passes and
published a complete 2560×1920, 24-bit BMP. Visual inspection of the complete
sheet confirms all sixteen full tiles, without the former half-frame clipping.
One distinct terminal Start press published one byte-identical copy; the
completed sheet and copy each contain 14,745,654 bytes, SHA-256:
`df102b4139a2ddcea0a2c6725d6d6a5d81bd1f86b927a08b73020053863a5eb1`.

F9 during the nonreturning terminal diagnostic retired that session. The
observer saw the actual PID-owned window disappear, did not resend the key,
then captured recreated normal Boot under the same PID/start/sealed-loader
identity and reused window ID. Actual main-loop reopening requires successful
old Host shutdown, owner release and PCM drain before advancing the epoch.
Normal `WM_DELETE_WINDOW` from the new Boot returned 0.

The accepted receipt verifies 86 sealed images, `ECHILD`, empty wait/task
ledgers, tree/FD retirement, control EOF and no supervisor `SIGKILL`.
All 20 protected inputs remain byte-exact; 68 actual artifacts were hashed.
Receipt:
`9610b0bb1aa5d2e046cfa8aad62b33e74b9be17eceaf2b17817927dcc53cc0b3`.
Bounded qualification:
`88e69ccf9445c61ee3dd82156cec8a263dc43864c3b32e8665491abf77ad6b2e`.

This qualifies the dedicated-owner print/reset/terminal-copy/disconnect path,
not publication-collision or early-capture cancellation. The inherited
UI-earned pair, software CPU Vulkan, llvmpipe, dummy PCM and keyboard limits
remain; no physical printer, device, hearing, Original pacing or Windows 11
runtime result is inferred.

### Final direct Driver exercise

The reviewed direct component consumer ran on a separate display and unchanged
earned pair: actual A advanced Pikachu to Pidgey; ordinary B inputs and a later
optional Z preceded dimming and Original result 23. The exact sampled B event
and message-toggle acceptance are not established. All 297 submissions,
consumer releases, presentations and GTL terminals agree; Source, Driver,
Host and audio retired normally with exit 0. Its 86 admitted images, `ECHILD`,
empty ledgers, closed retained FDs, no `SIGKILL` and 16 unchanged protected
inputs were verified. Receipt:
`0a2ab77cc5fdbf48cfd24f4090d228a3af317d1e2433e8867a8d326d2503c6a8`.
This separately exercises the direct creator-to-SDL inspection fence; it is
not a Root producer or product photo/scoring qualification.

### Whole-product private relink closure

The actual reviewed product's ordered link capture includes
`libisle-game-owner.a` with `game_owner.cpp.o`, and `libisle-game-host.a`
with `game_audio_driver.cpp.o`. The complete private kit was archived and
independently extracted under a path containing spaces and Unicode.
With producer repositories/build/SDK paths hidden by `bwrap`, all 23 actual
recipient commands succeeded: baseline and genuinely modified GNU lightning
builds, synthetic JIT marker/42/43 execution, replacement product relinks and
both products' help. Each adjacent-library output passes a 102-ELF closure
check with relative RUNPATH, no absolute `DT_NEEDED` or unresolved dependency,
and supplied libraries resolved inside its own `lib/`.

Kit archive:
`f93b1effd7716e9d24d8d40718f92f2cab10c708d55c20b28a8f39d8e4a2d7e0`.
Validation record:
`6c85da301350b938e2b38ebcff98c7412e6b7e42283faba84495f427d0442613`.
Parent verification checks all 13 recorded artifacts. Build-private
`ISLE_BUILD_RUNTIME_RELINK_KIT` remains enabled; no project source or frozen
GUI candidate changed. This proves private Linux replacement/relink and
adjacent-library composition, not ROM/product-JIT execution, a full CPack
Runtime archive, Windows 11, hearing or redistribution approval.

### Cross-collection initial thread stops

An actual optimized Native publication-collision cohort remains rejected:
its ownership ledger saw an unregistered initial stop, and a dictionary
formatting `TypeError` obscured the structured rejection. Its root was killed;
neither its partial output nor its cleanup promotes it to a qualification.
The exact Native scheduling cause is unproven.

The sole wait owner now retains only an unknown `SIGTRAP`/`PTRACE_EVENT_STOP`
across collection boundaries, under a fixed first-observation deadline.
Only a subsequently validated parent clone event registers that task.
Unknown tasks are never resumed or admitted; expiry, other unknown statuses,
inconsistent `ECHILD`, and process creation still reject. Critical mapping
freezes also drain pending initial stops before checking the kernel task set.
Structured failures retain their JSON details rather than joining dictionaries.

Three real-kernel regressions cover legal child-first ordering across a
collection boundary, deadline rejection with retirement, and continued
rejection of process creation. Seven selected regressions passed; the complete
suite ran 29 tests: 28 passed, one skipped because this kernel did not implement
the tested `clone3` creation. A separate invocation of the actual repaired CLI
ran an Own executable through 64 pthreads and 1,024 real approved library-load,
mapping and execute-protection operations: exit 0, admitted 86-image manifest,
12,783 syscall stops, `ECHILD`, empty ledgers, retired tree/FDs, control EOF,
unchanged preregistered inputs and no `SIGKILL`.
Smoke record:
`1ced6f7c0c336022198af9db799482d6a7be67e7dc43706da0a431e3b7ac609f`.
The old-source forced-order test timed out and supplies no assertion-level
before/after proof. No Native causal, Original, pacing or filter-policy claim
is inferred from these Own checks.

### Direct product, failure and installed Runtime qualification

The unchanged optimized `840a150a…` product also ran directly, without syscall
tracing or a sealed loader, on an exclusive display with a whole UI-earned pair.
Ordinary Gallery/F9/Print produced the complete sheet; a distinct Start produced
an identical copy. Both match the accepted traced sheet SHA-256
`df102b4139a2ddcea0a2c6725d6d6a5d81bd1f86b927a08b73020053863a5eb1`.
F9 disconnect recovered to actual natural Beach-attract pixels; ordinary
WM_DELETE returned 0, with ECHILD, no owned children/tasks or cleanup signals,
eight unchanged protected input entries and 161 hashed artifacts. Initial
clipped captures are partial surfaces only; later actual window movement
provided complete 640×480 acquisition. Sampled post-publication pixels were
black; no terminal display-correctness or Original parity claim follows.
Record:
`3b9735a21938773db5f693ef67f42e495e64974a4a88489808a34cc22506a590`.

A fresh strict-custody negative cohort used an actual O_EXCL/fsynced Own file
at the Native-created job's publication destination. Ordinary Print reached
genuine diagnostic photos, then Native reported a bitmap-publication failure
and exited 1 naturally. All 902 tasks retired, with ECHILD, empty ledgers,
FD/control EOF, no signals, 121 unchanged protected closure entries, unchanged
sentinel and no partial file. Execution-image custody is admitted; this is
not a positive product-success admission. Numeric EEXIST is an inference from
the preserved destination and no-replace `linkat`, not a journaled errno.
Record:
`d2d452a1eec8d2906211a62ad101c8c10fdf070cf703451c25f1c01164f58448`.

A separately preregistered direct cohort proves early capture cancellation.
The observer pinned the original empty Native partial inode read-only before
Print, then sent one actual F9 after data appeared beyond the valid 54-byte
header. Before any WM_DELETE, that same inode was unlinked with zero links
and final size 14,739,894, below the complete 14,745,654-byte sheet; neither
partial nor publication remained. Actual same-process Beach-attract recovery
preceded normal close, exit 0, ECHILD, empty owned tasks and 13 unchanged
protected entries. Sparse high-water length is not a capture counter; this
establishes rendered-frame data entry followed by early cancellation, not an
exact interruption within command 2 or diagnostic scanout timing.
Record:
`dc245f44a754b7691dd851243ac6ec505b29cf4f6fd98cdd00f328247b2a91ee`.
The earlier missing-directory attempt remains rejected, including its helper
error and cleanup signal. The new private owner's narrow kernel Z/X/gone
retirement fence was reviewed and exercised by an Own kernel classifier smoke,
but was not exercised by this Native return.

Fresh Runtime installation passed after supplying the existing supported
schema-2 `capture-deb-sdk` receipt for five reached extracted SDK DSOs and a
private pinned `patchelf`. The 936 archived Own files and explicitly separate
synthetic Git metadata stayed bound across a new configure/Release build/install;
all 1,957 selected build inputs remained unchanged. This is not an upstream
Git identity or an independently authenticated APT/source-build claim.

Installed ELF `a340149c…` ran `--help` with exit 0, then its separate GUI
cohort naturally reached actual 640×480 PRESS START Title and closed normally.
No LD_* variable or renderer-resource override was supplied. Actual kernel
mappings matched all ten staged application DSOs; staged shader inode
open/read/close events occurred with no competing staged-resource readers.
Inotify itself supplies no PID attribution. Both owners reached ECHILD with
empty trees and closed FDs; all 2,075 protected paths and the complete
109-file/nine-symlink stage inventory, including 93 notices, stayed unchanged.
Record:
`2300c1bd98c9889385c00f54d6ec634e390b25cdb55d46e6e952d27ecac219aa`.
The two incomplete prior installs remain failed evidence. Composition retains
HOLD/NOT APPROVED; no payload was published. These Linux software-renderer/dummy
audio checks do not establish hearing, pacing, Windows 11 or redistribution.

### Older empty-root campaign remains rejected

The frozen `18ae6aa` campaign ended after 36,556.50 seconds in its old custody
formatter: unregistered initial-stop status `8390015`, root -9, supervisor
SIGKILL, admission false and control EOF false. Tree/FD retirement and ECHILD
do not convert it to success. The current legal-order fix is not retroactive;
the exact Native scheduling cause remains unproven.

The independent after-retirement pixel audit supports recorded PID/start/
sealed-loader/window identity, but not fresh unobscured pixel attribution.
Three distinct nonblack captures and favorable pre-capture window trees do
not supply the missing interval visibility/repaint witness. Contamination is
not demonstrated; ambiguity is enough to reject visual/full-gate promotion.
Seven required captures are missing. No prefix is salvaged as campaign,
Save, Credits or Root-producer qualification.
Rejection record:
`e4854690eeb53bdb326f95b8924de5e98ee9fbea6e52bfde5ae30fb2e4cb1e88`.





## Passive shipping terminal evidence

`--terminal-report campaign|cold-boot DIRECTORY` observes the actual
`game_main → game_owner::Owner → Runtime` path, not a direct-Runtime diagnostic.
Disabled mode constructs no recorder. The v3 report reconciles bounded GAME and
main ledgers after join. Input records distinguish an accepted ticket, actual
publication, cancellation, and a Host transfer returned or withdrawn. Display
records distinguish the offered borrow, main's copy or decline, and GAME's
release. A copy ACK or FrameToken release is not presentation credit; actual
Host completion remains attributed to its original entry across scene retirement.
The GTL clock also reports each offered draw as abandoned or accepted, and each
accepted draw as drained with a completed, failed, or cancelled outcome. This
includes failures before a display offer and is not a separate GPU fence.
Unresolved or mismatched leases invalidate the evidence without hiding a report
whose owners have actually retired.

The original retirement callback runs first with its unchanged borrowed view.
Only copied scalars and owning immutable Save/completed-Boot publications enter
the recorder. Retired Save publications are not an exhaustive every-ACK ledger;
observed generations increase within each epoch, with gaps allowed. Qualification
uses only the final application epoch. A legitimate initial Oak Save/Title/
Continue detour does not impose a direct-first-course requirement.

Output is unavailable until real worker join and all admitted Host shutdown
receipts. Serialization occurs after native owners retire, uses exclusive
no-follow file creation, and preserves prior outputs on refusal. Canonical
payloads retain their row, epoch and generation provenance. Native predicates
do not prove temporal Mew acquisition, public-window visibility, accepted-profile
equality, a second process launch, or external OS custody.

Independent planner/reviewer findings produced failing-before regressions for
the first-Oak detour and `linked/` directory-symlink bypass. Both are corrected;
the integrated Release build and all 63 CPU CTests pass. The actual installed
candidate is `daa01ecac4911feed0e2e63ff95a1a82517ddb842fa65629e1e3e1a937a6ef5d`,
built from the recorded implementation bytes before publication:

| Actual installed scenario | Native exit | Native evidence | Observed public surface |
|---|---:|---|---|
| Default, report disabled | 0 | No report output | Animated intro; ordinary Start input |
| Campaign, closed early | 1 | Valid, component closure complete, campaign incomplete | Title/New Game → active Name card |
| Cold purpose, empty profile | 1 | Valid, component closure complete, missing Boot rejected | New Game/Options; no Continue |

Each used ordinary WM close, actual original-pidfd exit/reap/closure and both
pipe EOFs, without a Native termination signal or watchdog expiry. Requested
report directories stayed empty while the game ran. Installed shader discovery
needed no explicit override. Scope: Linux software Vulkan/OpenGL and dummy PCM;
no full shipping campaign, positive accepted-profile cold boot, physical-device,
Original-fidelity, Windows 11 or redistribution qualification.
Private smoke receipt:
`930dcab7e3fdda380ce5a806fb2571202c71004a139ba5d6bb31081aa939b10a`.

## Completed development campaign

A separate fresh Source-observing development run at `53c47f9` completed
60 sequentially saved trips and all seven natural course outcomes. It earned
four gear upgrades, all six Report signs and Mew, with 59 ordinary Report kinds
before Rainbow/Mew and 60 after the Mew Save. Final totals are 66 Report entries
including signs and 149,270 points. Credits18 retired with result8 after 3,639
completed Host presentations; the later active Title8 completed 132.

The Native process exited normally with code0 after approximately 4.53 hours.
Parent postclosure production-codec checks independently validated both slots:
generation59 and generation60; the final canonical image SHA-256 is
`00a8b590d0fd75191156b4e74f11b7ef2ffaa90492069689da1816491cc2ee58`.
The six preregistered selected inputs and shared diagnostic Photo object stayed
unchanged; this is not exhaustive compiler-input custody. Source counters and
the internal canonical reopen are development evidence only. Neither the profile
nor any successful prefix transfers into shipping acceptance. Shipping-thread
qualification, independent public-pixel timing, a second executable Boot and the
cause of historical failed cases remain separate.


## Idle production-owner startup-failure retirement

A separate Linux negative scenario uses engineering executable SHA-256
`daa01ecac4911feed0e2e63ff95a1a82517ddb842fa65629e1e3e1a937a6ef5d`.
An explicitly empty renderer-resource directory produces the exact
`Pinned LUS OpenGL shader resources are missing` diagnostic after the real GAME
worker starts but before profile creation or `start_epoch`. The target exits1
naturally, its worker exits0, and the fresh application-data directory stays empty.

Current sealed-image/syscall custody observes complete owned-task reaping,
`ECHILD`, empty trace/wait ledgers, pipe EOF and retained-FD closure, with no
supervisor termination signal or deadline exhaustion. New display/bus services
are separately owned and retired; no old campaign/controller is adopted.
This qualifies partial-Host failure and idle-worker wake/join only, not active
Runtime/RPC/display/audio/reset behavior, Original fidelity or Windows11.

## Current installed production startup and ordinary close

Current Linux installed ELF
`adcfe303a7b0bc20799f9f366ed8c2a308ffcf937a664d073c080e7aa3416afb`
passes two separate bounded startup/presentation/ordinary-close cells. The
fresh Runtime installation verifies all 108 regular files and nine symlinks
before execution; every payload hash, size and link target remains unchanged
after both cells. Install-time Git metadata is not an object-level reproducible
build attestation or a release grant.

| Execution cell | Renderer-resource evidence | Actual 640×480 presentation | Ordinary-close result |
|---|---|---|---|
| Regular staged ELF, no resource override | PID-attributed native worker opens of `stage/bin/../share/35mmisle/shaders/opengl/default.shader.glsl`; eleven actual staged executable mappings | HAL forest intro → Todd forest intro | Native/controller exit 0 in 0.264 s; both pipes EOF/closed; not sealed-custody or `ECHILD` acceptance |
| Strict sealed-image/syscall custody, explicit **staged** resources | Exact staged application and ten staged application DSOs; no default-discovery claim | Forest fade → Nintendo forest intro | Native/controller exit 0 in 8.229 s; all 90 tasks reaped, `ECHILD`, no remaining/pending/rejected tasks, pipe EOF and retained-FD closure |

The distinction is intentional: the existing sealed launcher executes memfd
loader/application paths, while ordinary installed discovery uses
`SDL_GetBasePath()`. A successful sealed launch cannot establish the ordinary
package-base premise. No fake executable path, build-tree fallback promotion
or single-run conjunction is claimed.

Each cell starts with fresh empty application data, default input enabled and
diagnostic dummy audio. Authenticated public captures show changing actual
content; the attributed target advertises `WM_DELETE_WINDOW` before receiving
exactly one ordinary close message. No gameplay button, F9 or terminal-report
purpose is supplied. Startup observation is bounded to 120 s and post-close
retirement to 60 s; neither watchdog, forced termination nor deadline expiry is
credited. New display/bus/observer owners retire separately, and the disposable
stage is removed after closure while its exact composition/receipts remain.
These cells do not establish campaign/cold-boot completion, numerical fidelity,
physical devices/hearing, Wayland, Windows 11 or publication approval.

## Installed Linux path, resize and profile-admission cells

One fresh private Runtime installation under `Runtime spaces 雪` exercised the
same installed ELF identified above, GNU 15.2 Release and the original shared
dependency composition. No build or reconfigure was performed. Its cached
configure record names `e3354d582b1bb4a5d29bcfc243704640decf76c0` plus tracked
diff `218a94d673c75699f3e9847ee308fdd81d633de11943f20e2af23cb63f50268f`;
this is retained provenance, **not clean/current-public source attestation**.

| Installed-product stimulus | Observed result |
|---|---|
| Unicode/spaces prefix, ordinary resource discovery | Changing actual HAL/forest presentation; ordinary close, exit0. |
| Absent ROM / owned wrong 16 MiB image with N64 magic | Both reject with exit1; wrong input remains unchanged. |
| Owned unwritable data root / profile lock directory | Renderer admission precedes visible filesystem/profile failure; exit1, no alternate save path. |
| Owned unwritable `XDG_CACHE_HOME` | Two traced `EACCES` failures; Mesa explicitly disables optional shader caching, continues rendering and closes ordinarily with exit0. |
| Attributed X11 resize and restore | Actual 640×480 → 800×450 → 640×480 geometry/captures, changing presentation at both extents; ordinary close, exit0. |
| Concurrent access to one whole earned-profile copy | Holder visibly reaches genuine Title; second installed process reports profile-open failure and exits1 in0.615s. Holder then closes ordinarily; both closed canonical files remain byte-exact. |

F14 requires correct writable paths/errors, not rejection when optional shader
caching is unavailable. The cache trace observes no alternative cache-writing
open or directory creation; disabling that cache is not a save-path fallback.
No acceptance criterion is changed. Source pair, installed inventory and
provider identities remain unchanged. Actual pixels confirm the resized
presentation, restored Todd scene and genuine `PRESS START` Title.

Original Native/controllers/readers retire naturally before owned stage,
configuration, authentication, display and bus cleanup. Compact qualification
`2404ea31832347dec9b24cb908ee78a3680e60162eef302a13b1e79efc19c33f`
and cleanup ledger
`3cc9380928c48d45c631f734d99e6658a01db0501a2474ceceae841638eceb3c`
retain exact observations. These are ordinary direct-child/metadata-trace
cells, not sealed-image, `ECHILD` or whole-tree custody. They do not establish
the full package loop, final campaign/profile cold boot, DPI/fullscreen/device
loss, physical hardware/hearing, complete Linux matrix or Windows11.
