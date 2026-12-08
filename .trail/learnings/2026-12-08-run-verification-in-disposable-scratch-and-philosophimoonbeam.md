---
title: Run verification in disposable scratch and retain selected evidence separately
author: PhilosophiMoonbeam
date: 2026-12-08
branch: main
id: l-34a03aa6
scope: repo
status: active
src: agent
touches:
  - AGENTS.md
  - tools/prepare_llvm.py
  - tools/prepare_rdp.py
---

## Decided
Run local verification in its own temporary directory because hand-built verification wrappers had retained entire home-level result trees. Stop the process group before removing scratch because capture workers can outlive their command.

## Tried and ruled out
Do not change tools/prepare_llvm.py or tools/prepare_rdp.py for this incident because they already scope staging to temporary directories. Reviewing those tools ruled them out as the source of ad hoc verification folders.

## Watch out
Retain deliberately selected private evidence separately because older directories can contain required negative or release evidence. Persistent jobs need an explicit supervisor and storage budget.

In the code:
- tools/verification_workspace.py uses /var/tmp and validates directory identity before cleanup.
- AGENTS.md makes the launcher the default for one-shot local Linux verification.
