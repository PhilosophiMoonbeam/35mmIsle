# Testing and developer checks

## Fast Path — default

Check the change and its directly affected callers. Start with file-specific diagnostics and the smallest relevant build and test targets. Read warnings from the actual build; editor diagnostics do not replace compiler or test results. Use a small representative input for a slow case instead of rerunning the full workload.

From the repository root, this Linux example needs CMake, Ninja and the native toolchain, but no ROM, extracted assets, or game checkout. Choose targets and CTest names that match your change:

```sh
cmake --preset linux-debug
cmake --build --preset linux-debug --target native-tests game-input-tests --parallel 2
ctest --preset linux-debug -R '^(native-tests|game-input-tests)$' --output-on-failure --no-tests=error
```

### Audit before adding a test

1. Find the closest existing tests and fixtures for the behavior and its callers. Extend an existing case or reuse its fixture directly when possible; do not stack fixture wrappers.
2. Identify a plausible regression the current tests miss. Give the case one real behavioral assertion: check an observable outcome that would fail under that regression, not wiring, source text, or a call that merely returns.
3. Name the case for the behavior, not a sprint, round, or assessment. Use deterministic synthetic inputs and keep setup isolated from other tests.

## OMP diagnostics

Launch `omp` from the repository root to load [project settings](../.omp/config.yml) and [language servers](../.omp/lsp.json). Keep 35mmIsle overrides there, not in universal OMP settings. Put `clangd` (18+) on the launch environment's `PATH`; `neocmakelsp` is optional. For work on the project's Python build, packaging, or verification code, add `pyright-langserver` and `ruff` from a local installation or isolated environment to the launch `PATH`.

`linux-debug` and `linux-release` generate a real `compile_commands.json` in their respective Ninja build directories at configure time. After `cmake --preset linux-debug` succeeds, activate its database from the root:

```sh
ln -s build/linux-debug/compile_commands.json compile_commands.json
```

The root link is ignored. If that path already exists (including a dangling symlink), inspect it and leave it alone unless you own it. Do not force the link. To switch, configure the desired local Ninja tree first (for example `cmake --preset linux-release`), remove only your previous symlink, and link to the new tree's `compile_commands.json`. If `build/linux-debug` already serves the private engine or RSP, leave it intact: run `cmake --preset linux-debug -B build/omp-editor` and link to `build/omp-editor/compile_commands.json` instead. Clangd uses its normal ancestor search with no compiler querying. Keep the build tree available and reconfigure when compile flags or targets change.

CMake's Visual Studio generator does not export a compilation database. For Windows editor diagnostics, optionally configure a separate Ninja tree from the x64 Visual Studio Developer shell and point a source-root symlink at its database. Keep the Visual Studio build tree intact and launch OMP from the same developer environment when using that database.

```powershell
cmake -S . -B build/windows-ninja-editor -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
```

After setup or switching databases, run these commands in OMP's Bash tool, not a regular shell. Substitute the specific files you changed. Clangd may still be indexing on first use.

```sh
lsp reload --file '*'
lsp status
lsp diagnostics --file tests/native_tests.c
lsp diagnostics --file tests/game_input_tests.cpp
lsp diagnostics --file tools/verification_workspace.py
lsp diagnostics --file CMakeLists.txt  # with neocmakelsp installed
```

Python discovery covers `tools/` and `tests/`. Pyright resolves shared build helpers from `tools/` and reports diagnostics for open files; run Ruff separately for lint and formatting. If a server is missing, check the launch environment and reload. `lsp diagnostics --file '*'` is not a substitute for file-specific CMake diagnostics; verify CMake changes with a focused configure even if the optional server is unavailable.

## Scoped formatting and linting

Use clang-format 21 (CI uses 21.1.8) and match CI's Ruff 0.17.3 when comparing results. Preview or check explicit, owned files only. Treat these as examples, not a list to check on every change:

```sh
clang-format tests/game_input_tests.cpp | diff -u tests/game_input_tests.cpp -
clang-format --dry-run --Werror tests/game_input_tests.cpp
clang-format --dry-run --Werror --lines=20:35 tests/game_input_tests.cpp
ruff check --no-fix tools/verification_workspace.py
ruff format --diff tools/verification_workspace.py
ruff format --check tools/verification_workspace.py
clang-tidy -p build/linux-debug tests/game_input_tests.cpp
actionlint .github/workflows/native.yml
```

Use the changed line range in files with unrelated formatting. Use clang-tidy only for relevant translation units in the selected real compilation database. Use actionlint for changed workflow files, including their inline shell; there are no tracked standalone shell scripts to scan. Review the output and make only intentional edits. Do not use recursive formatting, in-place formatters, or auto-fixes. Preserve original game, private, and admitted bytes unchanged; keep extracted and other game inputs, generated files, and vendored inputs out of these checks. Public fixtures and tooling inputs must be independently authored, not copied from game or private inputs.

For ad hoc, non-interactive Linux verification that produces scratch output, use the [verification workspace](../AGENTS.md#local-verification-scratch) from the repository root:

```sh
python3 tools/verification_workspace.py -- python3 /absolute/path/to/check.py
```

The command runs in a disposable disk-backed directory; use `ISLE_REPO_ROOT` or absolute paths to reuse an existing compatible build. Keep logs, captures, and other verification outputs out of commits and packages.

## Slow Path — release qualification

Use [Building](BUILDING.md), the [admission index](development/ADMISSION.md), and the [native workflow](../.github/workflows/native.yml) to select the existing build, test, packaging, and private-input qualification steps for the candidate and platform. A passing focused check or hosted job is not game, installed-product, or release qualification. Keep evidence tied to the exact build, dependencies, inputs, and exercised platform.
