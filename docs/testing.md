# Testing and developer checks

## Fast Path — default

Check the change and its directly affected callers. Start with file-specific diagnostics and the smallest relevant build and test targets. Read warnings from the actual build; editor diagnostics do not replace compiler or test results. Use a small representative input for a slow case instead of rerunning the full workload.

From the repository root, this Linux example needs CMake, Ninja and the native toolchain, but no ROM, extracted assets, or game checkout. Choose targets and CTest names that match your change:

```sh
cmake --preset linux-editor
cmake --build --preset linux-editor --target native-tests game-input-tests --parallel 2
ctest --preset linux-editor -R '^(native-tests|game-input-tests)$' --output-on-failure --no-tests=error
```

The hosted [editor-tooling workflow](../.github/workflows/editor-tooling.yml)
includes a Windows configure-only job. Its Linux job also runs the ROMless
replay-stop suites against a fresh authenticated Xvfb seat and a sealed synthetic
painter. These checks do not qualify installed gameplay or a target desktop.

### Audit before adding a test

1. Find the closest existing tests and fixtures for the behavior and its callers. Extend an existing case or reuse its fixture directly when possible; do not stack fixture wrappers.
2. Identify a plausible regression the current tests miss. Give the case one real behavioral assertion: check an observable outcome that would fail under that regression, not wiring, source text, or a call that merely returns.
3. Name the case for the behavior, not a sprint, round, or assessment. Use deterministic synthetic inputs and keep setup isolated from other tests.

## OMP diagnostics

Launch `omp` from the repository root to load [project settings](../.omp/config.yml) and [language servers](../.omp/lsp.json). Keep 35mmIsle OMP overrides there, not in universal OMP settings; native tool configurations such as `pyrightconfig.json` are shared. Put `clangd` (18+) on the launch environment's `PATH`; `neocmakelsp` is optional. For work on the project's Python build, packaging, or verification code, add `pyright-langserver` and `ruff` from a local installation or isolated environment to the launch `PATH`.

Configure the dedicated editor tree and activate its compilation database from the root:

```sh
cmake --preset linux-editor
test -s build/linux-editor/compile_commands.json && ln -sT build/linux-editor/compile_commands.json compile_commands.json
```

The root link is ignored. Before creating it, inspect any existing path, including a dangling symlink; leave it alone unless you own it. Do not force the link or reconfigure an active user's or private build. To switch databases, configure an available tree first (for example `cmake --preset linux-debug` or `cmake --preset linux-release`), remove only your own previous symlink, and link to that tree's `compile_commands.json`. Clangd uses its normal ancestor search with no compiler querying. Keep the selected tree available and reconfigure it when compile flags or targets change.

A matching user-level clangd `CompileFlags.CompilationDatabase` overrides ancestor discovery. If diagnostics appear to use the wrong flags, run `clangd --check=src/native.c --check-lines=1` from the root and inspect `Loaded compilation database from`. Keep intentional user overrides intact.

CMake's Visual Studio generator does not export a compilation database. In an x64 Visual Studio Developer shell, configure the separate Ninja editor tree, then start OMP in that same environment:

```powershell
cmake --preset windows-editor
```

Point a source-root symlink at `build/windows-editor/compile_commands.json`, following the same ownership and dangling-link precautions above. If symlinks are unavailable, add a checkout-scoped fragment to `%LOCALAPPDATA%/clangd/config.yaml`, substituting this checkout's absolute paths with forward slashes:

```yaml
If:
  PathMatch: 'C:/absolute/path/to/35mmIsle/.*'
CompileFlags:
  CompilationDatabase: 'C:/absolute/path/to/35mmIsle/build/windows-editor'
```

Preserve other user configuration and build trees. See [Debugging a native test with OMP](BUILDING.md#debugging-a-native-test-with-omp).

After setup or switching databases, run these commands in OMP's Bash tool, not a regular shell. Substitute the specific files you changed. Clangd may still be indexing on first use.

```sh
lsp reload --file '*'
lsp status
lsp diagnostics --file tests/native_tests.c
lsp diagnostics --file tests/game_input_tests.cpp
lsp diagnostics --file tools/verification_workspace.py
lsp diagnostics --file CMakeLists.txt  # with neocmakelsp installed
```

The shared root `pyrightconfig.json` sets Python 3.9 and basic checking for `tools/` and `tests/`, including imports from `tools/`. OMP reports Pyright diagnostics for open files only; optional Ruff diagnostics can appear alongside them. Run Ruff CLI separately for lint and formatting. If a server is missing, check the launch environment and reload. Wildcard LSP diagnostics do not replace a focused configure for CMake changes, even if the optional server is unavailable.

## Scoped formatting and linting

Use clang-format 21 (CI uses 21.1.8) and match CI's Ruff 0.17.3 when comparing results. Preview or check explicit, owned files only. Treat these as examples, not a list to check on every change:

```sh
clang-format tests/game_input_tests.cpp | diff -u tests/game_input_tests.cpp -
clang-format --dry-run --Werror tests/game_input_tests.cpp
clang-format --dry-run --Werror --lines=20:35 tests/game_input_tests.cpp
ruff check --no-fix tools/verification_workspace.py
ruff format --diff tools/verification_workspace.py
ruff format --check tools/verification_workspace.py
clang-tidy -p build/linux-editor tests/game_input_tests.cpp
actionlint .github/workflows/editor-tooling.yml
```

Use the changed line range in files with unrelated formatting. Use clang-tidy only for relevant translation units in the selected real compilation database. Use actionlint for changed workflow files, including their inline shell; there are no tracked standalone shell scripts to scan. Review the output and make only intentional edits. Do not use recursive formatting, in-place formatters, or auto-fixes. Do not add project hooks: they would auto-execute and duplicate scoped diagnostics and CI. Preserve original game, private, and admitted bytes unchanged; keep extracted and other game inputs, generated files, and vendored inputs out of these checks. Public fixtures and tooling inputs must be independently authored, not copied from game or private inputs.

For ad hoc, non-interactive Linux verification that produces scratch output, use the [verification workspace](../AGENTS.md#local-verification-scratch) from the repository root:

```sh
python3 tools/verification_workspace.py -- python3 /absolute/path/to/check.py
```

 The command runs in a disposable disk-backed directory; use `ISLE_REPO_ROOT` or absolute paths to reuse an existing compatible build. Keep logs, captures, and other verification outputs out of commits and packages.
 
 Use `--managed-cleanup SECONDS` before `--` when a command owns external resources that can outlive its process group. On interruption, the wrapper signals the owner first and allows up to that many seconds for cleanup before killing the group. The owner must create the empty, owner-only mode-`0400` file at `ISLE_VERIFICATION_CLEANUP_RECEIPT` only after those resources are gone. Missing or invalid receipts retain the private workspace so the owner can recover cleanup state.

## Slow Path — release qualification

Use [Building](BUILDING.md), the [admission index](development/ADMISSION.md), and the [native workflow](../.github/workflows/native.yml) to select the existing build, test, packaging, and private-input qualification steps for the candidate and platform. A passing focused check or hosted job is not game, installed-product, or release qualification. Keep evidence tied to the exact build, dependencies, inputs, and exercised platform. 
