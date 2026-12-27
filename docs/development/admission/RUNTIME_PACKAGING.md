# Runtime products and composition

Current preview9 delivery and the retained native LLVM composition are described
first; older execution records do not qualify the current backend or campaign.

[Admission index](../ADMISSION.md) · [Project README](../../../README.md)

Contents:

- [Preview9 feedback corrections and public delivery](#preview9-feedback-corrections-and-public-delivery)
- [Preview8 native LLVM composition and candidates](#preview8-native-llvm-composition-and-candidates)
- [Hosted G30 Runtime products and cold Album Replay](#hosted-g30-runtime-products-and-cold-album-replay)
- [Published Linux startup failure paths](#published-linux-startup-failure-paths)
- [Current downloaded Runtime ordinary input and cold edits](#current-downloaded-runtime-ordinary-input-and-cold-edits)
- [Runtime composition and private static-library relinking](#runtime-composition-and-private-static-library-relinking)

## Preview9 feedback corrections and public delivery

[Preview 9](https://github.com/PhilosophiMoonbeam/35mmIsle/releases/tag/v0.1.0-preview.9)
pins both Runtime archives, its tag and public source archive to
`b701ece83f6f0719a232b748e7f936244dcfc984`, not a later documentation commit.
All ten [native CI jobs](https://github.com/PhilosophiMoonbeam/35mmIsle/actions/runs/43700351783)
pass. The retained Windows/Linux candidates were independently resealed against
their exact extracted inventory and source; the final draft was downloaded
before publication. After publication, anonymous HTTPS downloads with curl
configuration and GitHub authentication disabled matched all seven asset hashes,
server digests and the six `SHA256SUMS` entries. `BUILD-RECORD.json` binds the
native jobs, candidate artifacts, executable identities and exercised scopes.

The corrections preserve address-sensitive callbacks through MSVC `/OPT:NOICF`,
restore the live lens scissor after detector copies and open SDL's system-default
playback policy rather than the first physical endpoint. The actual optimized
Windows PE matches 199 complete registry rows and retains all seven formerly
merged callback identities; its native host suite passes 64/64, including
process cancellation and audio transport checks. Actual RSP/RDP pixels cover all
four lens lanes and zoom-out restoration. An isolated two-endpoint software
backend observes default selection/migration and pinned-device removal.

The actual downloaded Linux executable renders Title, accepts one unconfigured
F9 with window-title feedback and remains running until ordinary window close.
It exits 0 with GAME joined/Host closed, no Native signals and all 126 payload
records unchanged. Loader resolution works without `LD_LIBRARY_PATH`;
required symbol floors remain `GLIBC_2.38`, `GLIBCXX_3.4.32`, `CXXABI_1.3.13`.
These checks do not establish a complete current-build campaign, Windows 11
gameplay, physical speaker/controller/GPU qualification or Original fidelity.
First-use LLVM compile pauses remain explicit. Preview8's original seven assets
and negative user evidence are preserved; its release notice links the repair.

## Preview8 native LLVM composition and candidates

The new production cutover selects source-backed LLVM **21.1.8**
(`2078da43e25a4623cab2d0d60decddf709aaea28`) native X86 ORC and the MIT
parallel-rsp helper subset at `9ab776a2ce28899769c4f911403234cac62fc799`.
There is no production GNU lightning, Windows mman, legacy JIT allocator or
private static-library replacement companion. The retired kit tools/wrappers
and kit-only generated-code jobs are removed; all actual CPU, ROMless consumer,
real CPU-Vulkan, host-renderer and portable-package checks remain.

`runtime-composition.json` inventories final staged bytes, selected source and
dependency preparation hashes, LLVM source inventory/build/cache/compiler
identity, actual platform packages and installed notices. LLVM's license and
selected third-party notices are installed under
`share/licenses/35mmisle/dependencies/llvm`; the project MIT does not replace
those terms. The source-backed native Windows dependency uses `/MT`, not a
prebuilt `/MD` workaround. Existing AMD64 import/no-redistributable-CRT checks
remain required.

The maintainer supplied a clean-room reverse-engineered Snap distribution
basis on 2026-11-03; the old missing-basis issue `16.8.7` is closed. This
[recorded disposition](../../planning/LICENSING.md#preview8-maintainer-disposition)
is not an independent legal opinion or blanket MIT grant. It is not an
automatic R1 hold on public preview8. Actual component notices/obligations,
archive privacy and runtime evidence retain their own scopes.

The hosted workflow retains full-host Windows ZIP and Linux TGZ candidates for
**14 days** only with explicit authorization: a repository Actions variable
`PREVIEW8_CANDIDATE_SHA` matching the exact first push to the canonical default
branch, or `workflow_dispatch` with `retain_preview8_candidate=true` (default
**false**). Ordinary branch pushes and PR runs do not upload. Publishing a
release tag does not start another Native or Editor run. A downloadable artifact
is not accepted until the exact run's full matrix passes. Neither path creates
a release; workflow permissions remain `contents: read`.

Before upload, `tools/prepare_runtime_candidate.py` compares every member of
the exact ZIP/TGZ with the independently extracted install-time inventory,
rejects missing/extra/duplicate/special/traversing entries, enforces bounded
Runtime paths and excludes private payload/file types and recognizable secrets.
Explicit archive directories are accepted only as strict ancestors of already
validated payload files; unexpected empty directories remain excluded.
`RuntimeNotices.cmake` also records the selected SDK **license-only** source
notice paths and SHA256 values before staging. Composition preserves that
producer selection as `producer_selected_sdk_notices`. The candidate accepts
regular files below the exact `share/licenses/35mmisle/dependencies/sdk/`
notice subtree only when their names and hashes match that producer inventory;
headers, libraries, unlisted files, SDK material elsewhere and secrets still
reject. This is not a general SDK whitelist or approval inferred from staged
filenames.
It verifies a clean immutable **full source commit** against the composition,
then exports only that committed public project tree through `git archive`.
External full source is fetched from the immutable pins and retained recipes,
not bundled from a developer's private build tree. The retained artifact has
only the Runtime archive, project source archive, composition, candidate
receipt and `SHA256SUMS`. Notices are inside the verified Runtime archive.
No ROM, extracted assets, SDK implementation/toolchain, profiles, captures,
object kits or whole build tree is uploaded.

The maintainer downloads, verifies hashes, extracts and smokes these exact
candidate bytes before separately authorized final `gh` publication. Hosted
Server 2022 compiler/package proof is not Windows 11 gameplay/device evidence.
The LLVM cutover does not inherit old campaign, fidelity, performance or
private relink acceptance merely because source/package generation succeeds.

### Bounded native task costs

The release IR pipeline uses **O1**; LLJIT's native-codegen optimization default
is unchanged. A private comparison changed only the IR pipeline from O2 to O1,
linked the same instrumented audio frontend, and ran three independent
512-task processes per case. Each process had a 60-second deadline. Both cases
used sound 14 and quota 640; the controlled case changed pitch after task 64,
pan after 128, and stopped the voice after 384.

The following are RSP-only thread-CPU measurements on the development Linux
host, not whole-game frame rates. Warm includes **every task 11–512**, including
late outliers; the controlled distribution includes active and idle tasks.
The old backend was rebuilt from public source `5787cb2`, not substituted by
an interpreter.

| Case | Backend | First task, three-run range (ms) | Warm median (µs) | Worst warm task (µs) | Warm tasks / CPU-second |
| --- | --- | ---: | ---: | ---: | ---: |
| Normal | Previous lightning | 3.052–3.151 | 74.840 | 130.264 | 13,195.3 |
| Normal | LLVM O1 | 462.513–474.654 | 71.043 | 4,309.404 | 12,391.4 |
| Controlled | Previous lightning | 3.018–3.075 | 71.013 | 130.614 | 16,656.7 |
| Controlled | LLVM O1 | 455.005–466.055 | 68.408 | 4,824.428 | 15,113.2 |

PCM and complete task-counter CSVs were byte-identical across all nine
old/O2/O1 processes per case. This is native-backend regression agreement,
**not Original audio fidelity**. LLVM is not uniformly faster: cold compilation
and late spikes remain materially worse than the previous backend, despite
lower warm medians. The spikes remain included. Subsequent private phase
instrumentation correlated tasks 122/142 with first compilation of a previously
unused region; IR optimization and native code generation dominated that cost.
This does not establish that all future latency outliers have the same cause.

O1 reduced mean first-task CPU by 7.5–8.5% and improved aggregate warm throughput
by 0.9–3.3% against O2 in this experiment. It is not a confidence-qualified or
strict Pareto improvement: the controlled median increased about 1.2% against
O2. These were sequential three-repeat experiments, not randomized trials.
O1 was selected to reduce measured first-use and tail costs without adding
tiering, another backend, or a runtime configuration surface.

## Hosted G30 Runtime products and cold Album Replay

Commit `43060723db3108cd59a87970fae18ba7f182a096` passes all ten jobs in
[CI run 39730790206](https://github.com/PhilosophiMoonbeam/35mmIsle/actions/runs/39730790206):
Linux GCC/Clang Debug/Release, MSVC x64 Debug/Release, the actual CPU Vulkan
renderer, MSVC canonical-renderer compilation and both complete native products.
The hosted products compile all 31 opt-in component consumers, run their
ROMless CPU contracts and qualify portable Runtime composition. These are
compiled Windows/Linux targets, not Windows ROM or hardware execution proof.

[Native preview 3](https://github.com/PhilosophiMoonbeam/35mmIsle/releases/tag/v0.1.0-preview.3)
publishes only the exact two hosted Runtime containers and `SHA256SUMS`.
All three uploaded asset sizes and digests are checked before publication;
the release targets the exact commit above.

| Runtime archive | Bytes | SHA256 |
| --- | --- | --- |
| `35mmisle-0.1.0-Linux-64bit.tar.gz` | 9,881,435 | `b6522f63d32f76e8a1b00815569237f2a8dca60112d0fe3b4e909a65e440a06f` |
| `35mmisle-0.1.0-Windows-64bit.zip` | 5,372,848 | `85ae266e1edd705246c786c988b22b0b3db53b79f5f571d44e648e4adb048668` |

The downloaded Linux archive contains the actual ELF64 x86-64 product;
the Windows archive contains the actual PE32+ AMD64 product. Runtime paths,
selected dependency notices and package-contained links are checked; no ROM,
OTR or canonical Save is distributed. Both extracted Linux CLIs execute
`--help` with exit 0 without alternate library or preload paths.

A separate cold process launches the exact downloaded Linux product, ELF
SHA256 `37c06db08f777d738ca6aa2596ff8f230dda5592bef92f54d21626887c509d86`,
with its bundled runtime closure and the entire acknowledged generation
41/40 pair listed above. Ordinary owned keyboard input traverses
Title/Continue/Oak/Album/Open/Enlarge. Literal captures show AB on the
selected Album page and the enlarged genuine Pidgey Replay. No Source
profile, photo, comment, pose, counter or completion is externally authored.

Normal WM shutdown joins with exit 0 after 479.984 seconds. Every protected
runtime/input file is unchanged; no error or forced cleanup is recorded.
Both canonical members remain byte-exact after shutdown. This qualifies
inherited-profile Linux UI, cold comment persistence, native photo Replay
and owner retirement on the shipping artifact. It does not transfer the
private observer's scalar wait/store proof, earlier fresh campaigns or
Oak-scoring checks, all-species coverage, audio-arithmetic/hearing parity,
Windows ROM/UI/device qualification or hardware-GPU proof to this cohort.

### Published Linux startup failure paths

The same downloaded preview-3 Linux ELF exercises these actual application
failure paths, not only the standalone ROM checker:

| Input or destination | Exit | Observed rejection |
| --- | --- | --- |
| No ROM argument | 2 | Usage; no game launch |
| Missing ROM path | 1 | Input cannot be opened |
| Short wrong input | 1 | Incomplete or unreadable image |
| Owned unreadable input | 1 | Input cannot be opened |
| Owned 16 MiB wrong image with N64 byte-order magic | 1 | Exact-US identity admission fails |
| Data-directory path is a regular file | 1 | Directory creation fails |
| Owned read-only data directory | 1 | Profile-directory creation fails with permission denied |

All admitted cases terminate without a timeout. The read-only-directory
case uses the already qualified EGL/CPU-Vulkan and dummy-audio environment
and records normal component destruction. An earlier GLX-only fixture
failed window creation; that result is not counted as permission proof.
The lawful ROM and the owned path-conflict marker remain unchanged.
Repeating the full-size wrong-image rejection against the entire existing
acknowledged profile preserves both generation 41/40 canonical members
byte-exact. No fixture modifies that profile's photo or comment.

This is Linux startup rejection and profile-preservation evidence. It
does not substitute for Windows ROM-backed error paths, filesystem
power-loss survival or an interrupted successful Save transaction.


## Current downloaded Runtime ordinary input and cold edits

The exact `891cc061d90862c5e1a5693e263fd72cc6560354` Linux artifact from
[CI 39905549421](https://github.com/PhilosophiMoonbeam/35mmIsle/actions/runs/39905549421)
executes through genuine SDL3/X11 EGL, llvmpipe and CPU Vulkan. Ordinary XTest
keyboard input reaches Title/Continue/Oak and the actual Report detail/Check/
return/reentry path. The profile is an isolated whole-pair copy of an actual
earned campaign; no profile fields, photographs, scores or progression are authored.

A real Beach photograph of the track/landscape has no Pokémon score. Camera
Check's actual Album Mark and confirmations retain it; PhotoCheck visibly changes
Album count from zero to one. Album executes three detail Delete→No cycles and
one main Delete→No without deleting the photograph. The actual onscreen character
grid enters `ABAA`, exercises B-backspace and restoration, then End retains the
comment. Arrange moves the photograph from the first slot into the empty second.
Oak Save→Yes, keep-going→No, visible Title and normal WM_DELETE exit 0 complete
the warm process.

A distinct process opens the exact post-Save pair on the same downloaded ELF.
Album shows one taken/59 left, the first slot empty and the second containing
the actual full photograph with `ABAA`. Report retains **61 Pokémon kinds,
six signs and 141,150 points**, not 67 Pokémon species or a complete 63-species
collection. Its actual Bulbasaur/River/Todd photograph scores 2,610; Check and
return/reentry execute. Both canonical members remain byte-exact during this
cold observation and normal shutdown exits 0. The original campaign pair is
unchanged. Animation-time non-transitions and harmless B-on-cover input remain
in the private action record; input labels alone are not state-transition proof.

| Evidence | SHA-256 |
| --- | --- |
| Downloaded Linux ELF | `c804b3df02a73bc65f3cbea14aa1a934c5f38cf40507ecdac809d7865ca55068` |
| Ordinary UI/cold observation | `dbe94f48b420d7e1f711f537077b2d8b6770192b01ee00d2769193c7c7c5bd2f` |
| Actual post-Save `save.a` | `de275b4d5a1d59378670145c942c99b596f65c2f43a612cba1ee82a9f9f61c1e` |
| Actual post-Save `save.b` | `35c34efefe7da0470fb02be9b425008787506ed582b7f27a462e32b8869e3f10` |

This is inherited-profile Linux UI/durability proof with a newly earned Album
photograph. It is not a fresh campaign, confirmed deletion, physical GPU/audio,
complete synthesis parity, Windows 11 gameplay or release-rights qualification.
ROM-derived images, saves and raw observations remain private.

## Runtime composition and private static-library relinking

**Historical pre-LLVM evidence only.** The following describes the old backend,
source-specific executions and retired kit, not current commands or a new
preview8 publication hold. The preview8 policy and composition above supersede
present-tense restrictions in this retained historical record.

The 2026-10-23 integration adds exact selected embedded/file-level notice
preparation, schema-2 install-time Runtime composition and an explicit private
whole-product GNU lightning relink target. Original application/runtime semantics
and dependency pins are unchanged. These mechanisms do **not** approve R1/R2.

`prepare_runtime_notices.py` checks selected LUS/ImGui/Monocypher/stb/JSON input
bytes, both embedded font identities and the generated icon-definition family.
It emits license-only excerpts, including Font Awesome/ProggyClean, StrHash64,
selected glob, Monocypher and nlohmann file-level attributions. No font/source
body is exported by this extractor. Canonical, exact Ubuntu and exact frozen
vcpkg header families are distinct identities. The vcpkg 3.12.0 port-version 2
applies `fix-4736_char8_t.patch` then `fix-4742_std_optional.patch` and installs
modular headers; two conversion-header overrides retain the other 44 canonical
pins. Archive, portfile, manifest and ordered-patch hashes identify that complete
family. Actual extractor execution accepts its reconstructed public inputs and
rejects a one-header reverted mixed family before output. Ubuntu/upstream mixing
and unknown alterations also reject. No generic newline or per-header alternative
is accepted. Configure, build and install recheck inputs and prepared payload.

Git newline defaults affect `git archive`, not only checkouts. Pinned dependency
clones now record `core.autocrlf=false` and `core.eol=lf`; the LUS archive command
sets both explicitly. A real Windows-style archive changes all six selected LUS
input hashes; explicit canonical settings match every existing pin. Full native
configure under isolated Windows-style global Git settings, actual build and
product help pass. No source hash or extractor rule is relaxed.

The final Runtime install records all staged files/symlinks except its own
manifest, actual compiler/linker/archiver/CMake hashes, selected public/prepared
source identities, selected package/toolchain/Windows SDK/vcpkg metadata and
original/staged Linux DSO hashes/RUNPATH rewriting. Flags follow the actual
selected configuration; an unset single-config build is identified explicitly,
not called Release. The record is a bounded candidate inventory, not an
object-level reproducible-build or fully locked OS/driver attestation.

`capture-sdk` binds actual source checkout/tree, compiler/cache/build recipe and
equal built/installed DSO bytes. Linux CI applies
`cmake/patches/sdl-pulse-missing-default.patch` to SDL3
`683181b47cfabd293e3ea409f838915b8297a4fd` before building. The receipt records
the changed tree, and the archive must select that SDK. `capture-deb-sdk`
binds explicitly selected extracted ELF files to exact retained regular DEB
members, archive hashes and declared binary/source package identities. It does
not fabricate source/compiler evidence or independently authenticate APT/source
correspondence. The actual five-DSO SDK capture succeeds; altered DSO bytes,
the actual wrong development archive and equal bytes at a different member
path all reject. Complete Runtime installs with a missing receipt or a removed
actually reached SDL identity fail without a candidate manifest; the valid
receipt is restored byte-exact. Notices alone cannot satisfy this provenance gate.

On CMake 3.27+, `ISLE_BUILD_RUNTIME_RELINK_KIT=ON` requests File API metadata
within the first configure/generate invocation, then captures the actual ordered
product link, recursive responses, non-system DSO closure and toolchain identities.
The ordinary build and standalone recipient library retain their 3.24 minimum.
A previously nonexistent Linux build completes all 600 steps and creates the kit
with one configure/generate invocation, without a manual query or bootstrap.
That kit builds its delivered library, executes generated 42/43 code and relinks
the entire actual product, whose help succeeds.
The private kit contains complete prepared lightning/mman source/build controls,
license/patch provenance, ordinary application link inputs and a relative recipe
replacing only lightning. The exact pinned upstream personal `.suo` cache is
hash-identified and omitted; no source or build control is omitted. Unknown
residue, stale capture, missing inputs, LTO-only material, implicit linker
options and unverified alternate-linker selection fail closed. Linux dependency
file outputs are relocated into the recipient output directory. Executable
and DSO runtime lookup is recipient-relative; indirect link-time lookup is separate.
Generated metadata/recipes omit producer paths; opaque private objects can retain
original compiled/debug paths and require separate privacy review.

Actual Linux Release compilation and all 59 CPU tests pass. A separately archived
kit is extracted into a spaces/non-ASCII recipient directory; the producer
worktree, build and prepared-source paths are physically unavailable during all
consumer commands. Baseline delivered lightning builds and executes generated
42/43 code with sequential/overlapping states, then relinks the entire actual
product and executes help. A genuine delivered-source `init_jit` modification
is rebuilt; generated-code execution observes its actual stderr marker, and the
entire modified product relinks and executes help. Original external SDK inputs
remain present, while matching System compiler/libraries are available; this
does not claim every producer-input path was withheld.

The newly linked modified executable is then used in a separate matching private
Runtime resource layout with fresh data and the admitted immutable ROM. With
the producer worktree unavailable, its genuine owned SDL window displays the
original JACK and BEANS intro, actual stderr contains the modified-library
marker and normal WM_DELETE closes the real process with exit 0. The producer
is restored. The modified executable SHA-256 is
`e5133f471c5019d7ca83079ed77fd9cdbf2e04a985c68e7b7a40ded866a9c9ab`.
This is actual combined-product startup/library-replacement proof, not transfer
of any complete campaign, audio-fidelity or Windows qualification.

A separate actual Release Runtime archive is independently extracted into a
Unicode/spaces path. Every one of its 117 file/symlink entries matches the final
composition record, and both extracted CLIs execute help. With previously
nonexistent user data and the producer worktree/build unavailable, the extracted
product presents the genuine Nintendo64 intro in its owned SDL window and closes
through normal WM_DELETE with exit 0. This is current Release package/startup
proof, not a new campaign or Windows/device qualification.

Native CI builds baseline/modified library companions, executes real generated
code, relinks the actual product and runs help. Producer roots remain available;
help is not a ROM-backed product-JIT proof. At source `a859a09`,
[run 39956071193](https://github.com/PhilosophiMoonbeam/35mmIsle/actions/runs/39956071193)
passes all ten native jobs. Both full host builds compile the product and all
consumer targets, pass 59 CPU tests, execute help and create the private kit.
Both native platforms build baseline and genuinely source-modified lightning,
execute generated 42/43 code with sequential/overlapping states, relink the
entire actual product against each archive and execute both products' help.
Native MSVC completes these commands in a Unicode/spaces recipient directory.

The Linux TGZ and Windows ZIP contain their final composition record and selected
notices. Windows PE inspection confirms AMD64 and the explicit platform-import
boundary, without redistributable CRT imports. Both extracted Windows CLIs
execute help from an unrelated Unicode working directory with a minimal System
environment. The run uploads zero artifacts: Runtime packages, objects and relink
material remain runner-local. Hosted Windows is Server 2022, not Windows 11
private-ROM gameplay or physical-device qualification.

Actual local regressions retain failing-before/passing-after evidence for the
multi-config undefined-variable guard and strict-CP1252 Unicode output. Wrong
single-config and extra multi-config selections still reject. Helper-owned
messages use strict UTF-8; native child output retains its native encoding.
No replacement characters, error suppression or CI-only workaround is used.
VS2022's actual x64 developer environment is selected before host configuration,
without invented SDK/library paths.

All new candidate archives and relink companions remain runner-local; automatic
GAME-derived binary uploads are removed. Historical published previews are not
compliance approval. The kit is never a Runtime/Source package input. MIT covers
original contributions only; GNU lightning, mman, GAME-derived objects and other
materials retain their own terms/dispositions. Private generation does not meet
public corresponding-source availability or resolve absent GAME redistribution
basis. R1/R2 publication and Windows 11/device-runtime gates remain open.

