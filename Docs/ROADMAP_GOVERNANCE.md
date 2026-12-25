# Roadmap Governance

`PLAN.md` is an execution contract, not a progress mood board. Its checkboxes must remain useful to someone deciding what the engine can do today.

## Status Rules

A roadmap item may use `[x]` only when all of these are true:

1. The exact behavior on the line exists in engine-owned code or a deliberately delivered repository artifact.
2. It is connected to the real runtime, editor, build, or automation workflow named by the item.
3. Focused verification exercises the behavior. Compilation is sufficient only for an item that explicitly claims compilation or project generation.
4. Platform and backend wording matches the tested coverage.
5. Known limitations are represented by separate unchecked items, not hidden behind broad completed wording.

The words `stub`, `placeholder`, `skeleton`, `scaffold`, `pending`, and `not implemented` are incompatible with a checked implementation item. A research or architecture document may be complete, but it belongs in the documentation inventory rather than masquerading as a runtime feature.

## Change Procedure

Before changing `[ ]` to `[x]`:

1. Re-read the item and its phase exit criteria.
2. Link the implementation in the commit or pull request description.
3. Add or identify a focused test or smoke workflow.
4. Run the behavior locally when practical.
5. Run `Scripts/CheckCodeStyle.ps1` or `Scripts/CheckCodeStyle.sh`.
6. Update the Current State section without claiming the whole phase is complete unless every exit criterion is met.

If only part is complete, rewrite it as two lines. The narrow completed behavior gets `[x]`; the remaining behavior stays `[ ]`.

## Closed Or Waiting

Added 2026-12-25. Ideas were lost because a check mark recorded that work had ended, not that the idea had arrived, and because a "no" or "later" was stored without what would undo it. Therefore:

- A trial that failed or proved nothing is not a check mark. It gets a row in `PLAN.md`, "Closed Or Waiting": whose idea, what the decision stood on (scene, build, machine, date, number of runs), and what brings it back. One version that failed under one condition does not close an idea.
- What a finished line leaves open gets an open line of its own in the same change. "Later", "deferred", or "remains" inside a checked line is a defect.
- A line that splits off tested code nobody can use yet keeps its usable half directly below it, next in the order.
- The coordinator reads the table when the goal, the machine, or the best test scene changes; before briefing work in that area; and at the start of each month together with a look outside for new methods and tools. Whatever comes back moves into "Order Of Work" in the same change.
- The user is told when one of their ideas is dropped or put off, and why.

## Batched Roadmap Work

Agents may integrate a small batch before a shared build and CI run when doing so avoids repeating expensive verification, but extra agents are not automatic. Use the orchestration rules in [../AGENTS.md](../AGENTS.md): one persistent owner per coherent vertical slice by default, additional agents only for independent value, explicitly disjoint scopes, and no duplicate orchestrator redo of delegated work.

A batch may combine or reorder items when that reaches the goal sooner (see Goal First in [../AGENTS.md](../AGENTS.md)). It must not depend on unfinished work outside the batch, and `PLAN.md` records the changed order.

Batch completion is evaluated per checkbox, not per build. Each slice must have distinct implementation ownership, focused behavior evidence, accurate current-state wording, and platform/backend scope. One passing build cannot check three items by itself. If only part of a batch meets its gate, check only that part and leave precise follow-up wording for the rest.

The primary agent must record why the items were safe to batch, prevent overlapping edits, reconcile the integrated result, and run the shared regression suite. The detailed agent and build coordination contract lives in [../AGENTS.md](../AGENTS.md); verification selection lives in [VERIFICATION.md](VERIFICATION.md).

## Review Rule

Code review must treat an unsupported checkmark as a correctness defect. Fix the wording or implementation before merge. CI validates obvious status-language violations, while reviewers remain responsible for whether the evidence actually supports the claim.
