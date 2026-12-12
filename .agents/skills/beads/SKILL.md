---
name: beads
description: Use in Beads repositories to resume, plan, claim, or close durable project work; track blockers and follow-ups; or recover handoff notes and project facts.
---

# Beads

Use `bd` for durable project work and shared facts. Keep single-turn scratch local, not in the project tracker. Do not use Markdown TODOs or `MEMORY.md` as project state.

## Bootstrap

If context is missing or stale, run `bd prime`. If it prints nothing, check `bd where`. If you cannot confirm the intended workspace, stop before writing. Prefer `--json` for programmatic parsing of issue queries.

## Resume or Pick Work

- **Resume a specific change:** Use its issue ID, or find it with `bd list --status=in_progress` and `bd list --status=open`. Read the issue with `bd show "$id"` for scope, owner, blockers, and handoff notes. Do not pick a sibling issue if you cannot identify the requested work.
- **Pick new work:** Use `bd ready` within the authorized scope; for an epic, use `bd ready --parent "$epic"`. Skip container epics. An empty ready list does not mean work is done: check `bd blocked` and `bd list --status=in_progress`.
- **Claim before editing:** Run `bd update "$id" --claim`. If the claim fails or another actor owns the issue, do not edit or override the claim. Parallel workers must use distinct, stable identities (`bd --actor "$worker" update "$id" --claim`). A repeated claim by the same actor can succeed.

## Plan New Work

Use one issue for an isolated change:

```bash
bd create "Validate export rows" --description="Reject invalid rows; verify with the export tests." --type=task --priority=2
```

**Mandala for multi-workstream changes:** Plan a root epic with optional sub-epics. Gate independent leaf tasks on shared contracts, run ready leaves with disjoint write scopes in parallel, and converge on an integration task.

- For larger work, group related issues under an epic with `--parent="$epic"`. Add sub-epics only for independently owned workstreams. Give each leaf an objective, owned paths, contracts, and a verification command.
- Parent links group work; `bd dep add "$blocked" "$blocker"` makes the first issue wait for the second. Gate consumers on shared contracts and integration on its inputs. Link leaves unless an entire workstream must wait.
- Dispatch authorized leaves by ID with disjoint write scopes. A ready result is not a claim or permission to dispatch. Refresh readiness after relevant completions. The coordinator owns integration and delegates verification and closure explicitly.

## Handoff or Close

- Claim and update issues as work proceeds. For unfinished work, leave the issue unclosed and use `bd update "$id" --append-notes "Progress; remaining work; last check and result; next action."` Use update flags, not interactive `bd edit`.
- File discovered work separately. Add a blocking edge only for a real prerequisite. For optional follow-up provenance, use `bd dep add "$followup" "$source" --type=discovered-from`.
- Use `bd remember "Durable project fact"` for reusable facts, not task progress. Recover facts with `bd prime`, or look up keys with `bd memories` and read one with `bd recall "$key"`.
- Close only after the required checks pass. If you lack closure authority, report evidence to the coordinator. Use `bd close "$id" --reason="Changes and passing checks"`. Close containers only after required children and integration checks pass.