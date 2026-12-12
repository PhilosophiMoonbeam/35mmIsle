# Agent Instructions

The `35mmISle` project is the native port of decompiled Pokémon Snap (1999) to modern systems, using [libultraship](https://github.com/Kenix3/libultraship/) (LUS).

This project uses **bd** (`beads`) for issue tracking. Organize and execute work with best possible concurrency, multi-agent fanouts whenever applicable.

To ensure focused attention in your work we always prefer effective Progressive Disclosure schemes and Terse Standard Technical English prose.

- **Git & remote pushes:** Regularly push to the remote (`git push`, `bd dolt push`).
- **Subagents:** Handle bounded changes directly. Delegate to subagents only when parallel work or isolated investigation genuinely helps, with clear file/task ownership; subagents should not spawn subagents.
- **Checks & deployment:** Run focused checks proportional to the change. Prefer applicable Language Server, Linting and Formatting as '.omp/' settings. Follow [testing policy](docs/testing.md): Fast Path by default, Slow Path for release, the test-audit authoring gate, and no sprint-, round-, or assessment-named tests or stacked fixture wrappers.

<!-- beads-integration:start -->
## Planning Work - Beads bootstrap

Use `bd` for all project task tracking, not TodoWrite, TaskCreate, or Markdown TODO lists. Read your available `beads` skill. Run `bd prime` when Beads context is missing or stale. Keep persistent project knowledge in Beads with `bd remember`, not `MEMORY.md` or ad hoc memory files.
<!-- beads-integration:end -->

<!-- trail:start -->
## Trail — repo context graph

This repo is indexed in `.trail/cache/`: small linked markdown nodes that explain each
system and carry exact file:line spans, kept in sync with the code through git.

For ANY task here — understanding how something works, finding where code lives,
or scoping a change — get context from the graph before grepping or opening
source files. Re-ask freely (it's cheap) and reuse literal identifiers you
already have (symbol, error string, file name) as the query. New to this repo?
Run `trail map` first — a token-budgeted orientation (dir clusters, hubs,
hotspots), no LLM, no key.

- Run `trail ask "<your question>" --source` → ranked nodes with the relevant
  code spans inlined (each hit's ≤8-line crux by default; `--full` for whole
  definitions when the crux isn't enough). Match the tool to the task shape:
  for understanding or editing, the top node IS the answer — cite its
  `covers:` file:line spans and edit straight from `--source`. For
  exhaustive tasks ("every occurrence / every caller of this pattern"), ranked
  results are top-N, not complete — run `trail grep "<literal>"` instead
  (exhaustive over indexed files, grouped by enclosing symbol), falling back
  to raw `grep -rn` only for unindexed files.
- `trail skeleton <file>` → every definition's signature + span, ~10× cheaper
  than reading the file; use it to skim an API surface.
- `trail callers <symbol>` gives precomputed, exact edges — who calls this.
  Add `--direction out` for what it calls, or `--depth N` to walk
  transitively for the full blast radius. For structural questions, skip
  ranking and use this directly.
- Or browse: `.trail/cache/INDEX.md` lists every node; follow the links.
- Monorepos and folders of multiple repos rank fairly across sub-projects —
  hits carry `[scope/]` labels naming which one they're from. Narrow with
  `trail ask "<task>" --in <scope>/` once you know where you're working.

If a returned span is truncated ("+N more lines"), open the file at that exact
range before finalizing. Only open source files when a node genuinely lacks a
needed detail, and then at the exact file:line the node points to — never
re-read whole files.

After big code changes, refresh the graph with `trail build` (deterministic,
no API key, $0).
<!-- trail:end -->

<!-- resource-lifecycle:start -->
## Resource lifecycle and disk usage

Reuse compatible build trees, dependency caches, environments and development
containers without compromising isolation; avoid per-run clones and copies.
Treat per-run resources as disposable unless persistence is explicitly required.
Namespace or label owned containers, volumes, worktrees, browser profiles and
scratch; register cleanup before acquisition, clean up on success, failure and
interruption, and reconcile verified inactive leftovers on startup. Replacing
owned disposable containers must retire the old containers and anonymous volumes;
remove named volumes only with verified ownership and explicit disposable status.
Preserve active/shared services, persistent data, secrets, unique work and required
backups; never use broad host-wide pruning. Put large scratch on verified
disk-backed storage, not RAM-backed `/tmp`. Set size, age and count budgets for
caches, logs, captures and retained runs; keep compact evidence, bound concurrency,
verify cleanup and space afterward, and report intentional retention with its
purpose and expiry.
<!-- resource-lifecycle:end -->

### Local verification scratch

Use the disposable workspace for new ad hoc, non-interactive Linux verification,
including commands that write local captures or build copies.

```sh
python3 tools/verification_workspace.py -- python3 /absolute/path/to/check.py
```

The command starts in a private directory on disk-backed `/var/tmp`, with
`TMPDIR` and `ISLE_VERIFICATION_WORKSPACE` set to that directory and
`ISLE_REPO_ROOT` set to the checkout. Keep generated
checkouts, captures, profiles and logs there. Reuse existing compatible build
trees by absolute path. Keep child processes in the command's process group.
Keep mounts outside the disposable workspace.
Before the command exits, copy only selected evidence to a designated private
location and record its purpose, byte budget and expiry. Preserve required
negative evidence and follow its existing handling restrictions.

Do not create new `~/35mmisle-*` run directories or copy entire scratch trees
for handoff. For workflows that intentionally outlive a command, designate an
owner, a disk-backed location and a bounded capture budget before launch.
