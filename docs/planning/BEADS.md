# Beads contract mapping

## Authority and use

**Live execution epic: `bd_35mmIsle-mda`.** The closed implementation epic `bd_35mmIsle-v4u` and planning epic `bd_35mmIsle-b7h` remain historical sources. A legacy closure records supersession or archival, not product acceptance. Read its close reason for the successor and its original record for evidence and comments.

**Beads is the source of current status, claims, blockers, and closure.** [ROADMAP.md](ROADMAP.md) and [VALIDATION.md](VALIDATION.md) still define the acceptance contracts; this page does not track progress.

```sh
bd prime
bd show bd_35mmIsle-mda
bd ready --parent bd_35mmIsle-mda --label mandala-leaf --limit 0
```

The root groups work into independent sub-epics. Read each ready leaf's owned surfaces, inputs, evidence boundaries, and focused check before claiming with `bd update <id> --claim`. Run disjoint leaves in parallel; use one owner for any shared interface or evidence resource. Parent links group work; `blocks` gates the leaf that consumes an unfinished input. Integration uses the accepted leaf receipts, not parent status or historical cohort success. A ready leaf is neither a claim nor authorization to launch a restricted experiment. Git publication and Dolt synchronization are distinct operations.

## Autonomous execution and local blockers

The orchestrator has standing authority to order, split, add, and close work within the project's existing scope. The architect decides shared contracts, implementation choices, and admitted alternatives; an independent reviewer challenges the design and evidence. The orchestrator resolves disagreement against the recorded contract, using another independent review when the evidence is inconclusive. Routine engineering, review, and issue changes require no user approval. This includes ROMless work and bounded Native cases already covered by the exact input, host, and use admission. Record the applicable admission and reviewer decision before exercising it.

1. Inspect ready, blocked, and `in_progress` leaves. Freeze shared contracts before dispatching their consumers. Claim each leaf with a distinct stable actor and fan out every non-overlapping slice that available resources permit. Assign exclusive ownership of shared paths, build trees, profiles, displays, and devices.
2. Have the implementer hand off the exact changes, invalidated evidence, and suggested checks. The independent reviewer checks behavior and acceptance; the orchestrator runs the smallest checks that cover the unit and affected callers after its edits settle. Record the candidate, actual commands and results, and proof limits. A red check goes back to the owner. After the orchestrator records acceptance, the current assignee closes the verified leaf or explicitly transfers the claim to the orchestrator with `bd update <id> --if-assignee <worker> --if-status in_progress --assignee <orchestrator>` under the worker's actor. Never force-close a worker's live claim. Do not start dependent work before its input passes.
3. File discoveries under their owning workstream with `mandala-leaf`, a bounded deliverable, owned surfaces, and a focused gate. Use `discovered-from` for provenance; use `blocks` only when a consumer cannot meet its acceptance without that output. Recompute readiness and check cycles after changing dependencies. Continue independent lanes while real prerequisites are held.

**Agents own the first review and verification attempt for every gate.** Inspect the applicable evidence and independently run every reachable, authorized portion before asking anyone outside the agent team. Use an already permitted environment, approved observer, or alternative proof if it satisfies the *same* criterion. The user is not the default reviewer, tester, run operator, or evidence collector. Optional user feedback does not gate implementation or qualification.

An empty ready queue is not exhaustion. Split off independently verifiable work, and record the exact attempted checks and results (or why a required check could not lawfully run), remaining predicate, and condition for reopening. Keep independent work moving. Ask the user only for a specific input, observation, access, or decision that no agent or other authorized resource can supply. Do not ask them to repeat engineering verification or adjudicate agent evidence. Missing rights, protected bytes, physical observations, hardware, or authority remain local holds; Original capture, campaign custody and stop conditions, Windows activation, and publication retain their specific gates.

## Work-unit and dependency IDs

The table is the historical handoff mapping. Dependencies below are prerequisites of the row, not tasks blocked by the row. Use the live root for successor IDs and live leaf-level gates.

| Unit | Contract | Actual Beads ID | Prerequisite units | Prerequisite Beads IDs |
| --- | --- | --- | --- | --- |
| W00 | Source, legal and ROM authority / R | `bd_35mmIsle-v4u.1` | None | None |
| W01 | Baseline reconciliation / R | `bd_35mmIsle-v4u.2` | W00 | `bd_35mmIsle-v4u.1` |
| W02 | Original-region fixture process / R + original tooling | `bd_35mmIsle-v4u.3` | W00, W01 | `bd_35mmIsle-v4u.1`, `bd_35mmIsle-v4u.2` |
| W03 | Build and ABI foundation / I | `bd_35mmIsle-v4u.4` | W00, W01 | `bd_35mmIsle-v4u.1`, `bd_35mmIsle-v4u.2` |
| W04 | Scheduling, time and RNG semantics / R | `bd_35mmIsle-v4u.5` | W02, W03 | `bd_35mmIsle-v4u.3`, `bd_35mmIsle-v4u.4` |
| W05 | Validated asset decode and relocation / I | `bd_35mmIsle-v4u.6` | W01, W02, W03 | `bd_35mmIsle-v4u.2`, `bd_35mmIsle-v4u.3`, `bd_35mmIsle-v4u.4` |
| W06 | Custom ucode and render/photo feasibility / R + limited original experiment | `bd_35mmIsle-v4u.7` | W02, W03 | `bd_35mmIsle-v4u.3`, `bd_35mmIsle-v4u.4` |
| W07 | Real host scheduling integration / I | `bd_35mmIsle-v4u.8` | W04, W05, W06 | `bd_35mmIsle-v4u.5`, `bd_35mmIsle-v4u.6`, `bd_35mmIsle-v4u.7` |
| W08 | Initial original-scene rendering / I | `bd_35mmIsle-v4u.10` | W05, W06, W07, W12 | `bd_35mmIsle-v4u.6`, `bd_35mmIsle-v4u.7`, `bd_35mmIsle-v4u.8`, `bd_35mmIsle-v4u.9` |
| W09 | Input and fixed-step course gameplay / I | `bd_35mmIsle-v4u.11` | W04, W08 | `bd_35mmIsle-v4u.5`, `bd_35mmIsle-v4u.10` |
| W10 | Photo capture, reconstruction and Oak evaluation / I | `bd_35mmIsle-v4u.12` | W06, W09 | `bd_35mmIsle-v4u.7`, `bd_35mmIsle-v4u.11` |
| W11 | Native save, album and report / I | `bd_35mmIsle-v4u.13` | W10 | `bd_35mmIsle-v4u.12` |
| W12 | Native original audio / I | `bd_35mmIsle-v4u.9` | W02, W04, W05, W07 | `bd_35mmIsle-v4u.3`, `bd_35mmIsle-v4u.5`, `bd_35mmIsle-v4u.6`, `bd_35mmIsle-v4u.8` |
| W13 | Complete original game progression / I | `bd_35mmIsle-v4u.14` | W10, W11, W12 | `bd_35mmIsle-v4u.12`, `bd_35mmIsle-v4u.13`, `bd_35mmIsle-v4u.9` |
| W14 | Desktop/backend fidelity qualification / I + evidence | `bd_35mmIsle-v4u.15` | W13 | `bd_35mmIsle-v4u.14` |
| W15 | Native packaging and release gate / I | `bd_35mmIsle-v4u.16` | W00, W14 | `bd_35mmIsle-v4u.1`, `bd_35mmIsle-v4u.15` |

The historical graph retains all 16 work units and 34 acyclic acceptance relationships. W12 remains prerequisite to full W08 qualification; numeric IDs do not imply execution order. The amended [H9 implementation contract](ROADMAP.md#source-closed-startup-implementation-h9), recorded in `bd_35mmIsle-v4u.10.6`, permits source-closed startup work before whole-corpus qualification. Neither that amendment nor legacy closure waives any acceptance criterion.
