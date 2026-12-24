# Workspace Agent Instructions

These instructions are the persistent operating contract for any AI or human agent working in this repository. Do not rely on chat memory, screenshots, or another agent's summary when repository evidence is available.

## Goal First

The user's direction (2026-12-24): look at the goal; the steps need not be followed exactly, because the repository became overconstrained.

This section is for the coordinator: the session that talks to the user. Agents it assigns follow their brief.

- Work toward the user's goal and the North Star in `PLAN.md`. Roadmap items, slice boundaries, budgets, and procedures here are defaults that serve it, not the goal.
- The coordinator may merge, split, reorder, simplify, or drop steps, and pick another mechanism, when that reaches the goal better. Do it without asking, say what you changed and why in one line, and update `PLAN.md` to match.
- Prefer visible, working results over more contracts, evidence markers, or process. Remove a process rule that costs more than it protects.
- Research is kept: findings, measurements, and rejected options are marked superseded, never deleted. The coordinator uses [Docs/COORDINATOR.md](Docs/COORDINATOR.md) to consult them and puts what matters in each brief.
- Assigned agents never edit `Docs/`, `council-notes/`, `AGENTS.md`, `CLAUDE.md`, `PLAN.md`, `PRODUCT.md`, or `DESIGN.md`. They report proposed changes, and the coordinator decides. They may append to `HANDOFF.md`.
- Four things stay fixed: report honestly what ran and what did not; never weaken a test to pass it; never lose user work or data; ask before spending money, publishing beyond this repository, or irreversible actions.
- Where another rule in this repository conflicts with this section, this section wins.

## Start Here

Read what the task needs, not everything:

1. Read this file.
2. Read [PLAN.md](PLAN.md) for current state and execution order.
3. Use [Docs/README.md](Docs/README.md) to find other documents.
4. Changing roadmap checkboxes: [Docs/ROADMAP_GOVERNANCE.md](Docs/ROADMAP_GOVERNANCE.md).
5. Writing nontrivial tests: [Docs/TESTING_STRATEGY.md](Docs/TESTING_STRATEGY.md).
6. Build, test, and evidence commands: search [Docs/VERIFICATION.md](Docs/VERIFICATION.md).
7. Editing a subsystem: its nearest `OWNERSHIP.md` and its contract in [Docs/Architecture/README.md](Docs/Architecture/README.md).

For a broad architecture audit, read every document listed in `Docs/README.md`.

## Documentation Authority And Conflicts

- `PLAN.md` alone owns current implementation state, roadmap order, and completion checkboxes.
- `PRODUCT.md` owns product goals and user-facing principles. `DESIGN.md` owns editor visual and interaction rules.
- `Docs/Architecture/*` owns technical decisions and implementation contracts. ADRs record choices and their consequences; research/reference documents do not override accepted contracts.
- `Docs/DEPENDENCIES.md` owns admitted dependency versions, licenses, and integration boundaries.
- `OWNERSHIP.md` files own directory/module scope and forbidden dependencies.
- Source code, tests, runtime captures, and CI are the evidence of actual behavior. When prose disagrees with evidence, do not rationalize the mismatch: report it and update the relevant current-state or contract document in the same scoped change.
- A user instruction can change project direction. If that change is intended to persist, update the repository documents that future agents will read; do not leave the decision only in chat.
- If two documents conflict, choose what serves the goal, fix the losing document, and say so. Ask only when the choice is hard to undo.

## Research Fidelity And Mechanism Preservation

- Treat user-supplied chats, transcripts, screenshots, diagrams, and external critiques as source material. Before compressing them into a decision, extract the named mechanisms, operation order, timing/control point, defaults, alternatives, trade-offs, caveats, and unresolved claims.
- Do not replace a specific mechanism with a broader label when that loses the reason it was supplied. For example, an RTSS-ASYNC-inspired inter-frame wait, a submission gate, Front Edge Sync immediately before `Present`, and Reflex-style latency control are distinct hypotheses, not one “frame pacing” item.
- Separate four evidence levels in durable docs: the source's claim, the agent's inference, the accepted project decision, and behavior verified in this repository. Community posts and assistant chats may motivate a bake-off, but they are not implementation facts until confirmed by primary documentation, code inspection, or engine-owned measurement.
- When a supplied source changes project direction, write the mechanism and its provenance into the authoritative architecture contract and put implementation/verification work in `PLAN.md`. Do not leave the only recoverable version in chat or reduce it to a generic summary future agents can misread.
- Before handoff, compare the edited contract element-by-element with the supplied source. If a named mode, ordering constraint, default, or warning was intentionally rejected, record that rejection and why instead of silently omitting it.

## Intent-First Review, Contract Challenges, And Minimality

- Begin review with the architecture, mechanism, invariants, failure behavior, and user-visible evidence. Prefer a concise implementation explanation plus targeted questions over an indiscriminate code dump. This reallocates attention; it does not prohibit source inspection.
- Inspect source directly when risk warrants it or evidence and explanation disagree. Synchronization/lifetimes, unsafe/native boundaries, serialization/migration, security/permissions, persistent data loss, and performance-critical allocation or scheduling require proportionate implementation review.
- Accepted contracts remain authoritative but are challengeable by evidence. Pause the affected slice, record the contradiction and reproducible evidence, identify the affected invariant, propose the smallest coherent contract change with alternatives/migration/verification impact, obtain the required authority, update the authoritative document, then resume. Never silently route around a contract.
- Prefer the smallest mechanism satisfying a concrete current requirement. New abstractions, modules, extension points, or dependencies must name a current consumer, the simpler alternative considered, the behavioral/verification boundary they create, and how they can be removed or replaced. Do not add generic infrastructure for hypothetical consumers or duplicate an existing authority.
- Expose concise plans, progress, mechanism decisions, tool actions, and evidence so the user can interrupt, correct, and resume work. Do not equate explainability with disclosure of private chain-of-thought.
- Architecture-changing commit messages must explain what changed and why, motivating evidence/source, important rejected alternatives, compatibility/deferred work, and verification.
- A durable handoff must leave the objective, accepted decisions, actual current behavior, evidence, limitations/blockers, working-tree state, and next ordered work recoverable from repository files. After compaction or a new chat, trust the repository over a summary.
- The complete repository-agent and future product-agent decision lives in [Docs/Architecture/AI_AUTOMATION_ARCHITECTURE.md](Docs/Architecture/AI_AUTOMATION_ARCHITECTURE.md).

## Workspace Scope Map

| Path | Scope |
| --- | --- |
| `Engine/src/Engine/Core` | Application lifecycle, layers, windows, logging, assertions, command-line handling, and lightweight utilities. Public Core headers and reusable services must not depend on renderer, scene, assets, scripting, or editor code; `Application.cpp` is the narrow composition-root exception allowed to sequence public renderer lifecycle/timing APIs, as defined by Core `OWNERSHIP.md`. |
| `Engine/src/Engine/RHI` | Backend-neutral GPU device/resource/command contracts and NVRHI-backed implementations. No scene, material, or editor policy. |
| `Engine/src/Engine/RenderGraph` | Pass/resource declarations, dependency compilation, lifetime/state planning, execution scheduling, and transient-resource policy as those stages are implemented. |
| `Engine/src/Engine/Renderer` | High-level rendering, presentation bridges, shader management, scene rendering, and renderer diagnostics. Depends on RHI/render graph; does not own gameplay entities. |
| `Engine/src/Engine/Scene` | Entity/component authoring facade, scene data, serialization, cameras, and future runtime extraction. No editor panels or backend-native GPU types. |
| `Engine/src/Engine/Assets` | Asset identity, import, metadata, cooked artifacts, dependency tracking, reimport, and streaming inputs. It does not render. |
| `Engine/src/Engine/Jobs` | Worker scheduling and task dependencies. It does not own renderer, scene, asset, or editor policy. |
| `Engine/src/Engine/Math` | Backend-neutral numeric types, transforms, and canonical world-grid conversion, normalization, composition, and bounded sector queries. It does not own Scene persistence, per-view origin state, terrain/physics partitions, or renderer policy. |
| `Engine/src/Engine/Terrain` (planned; Phase 7) | Terrain sources, tile identity/artifacts, generation scheduling, caches, and edit layers. No renderer passes, physics world, Scene entities, editor UI, or native graphics types. |
| `Engine/src/Engine/Water` (planned; Phase 8W) | Water-body/profile identity, bounded simulation policy, deterministic surface queries, and immutable snapshots. No terrain generation, renderer passes, physics world, Scene entities, editor UI, or native graphics types. |
| `Engine/src/Engine/Physics` (planned; Phase 11) | Backend-neutral fixed-step world, handles, commands/results, and collision/query contracts. No Scene entities, asset importing, editor UI, renderer passes, or native graphics types. |
| `Engine/src/Engine/Platform` | GLFW/headless and future OS services hidden behind engine interfaces. |
| `Engine/src/Engine/UI` | Engine/editor tool UI integration such as ImGui. Native graphics access is limited to documented UI/presentation bridges. |
| `Engine/src/Engine/Diagnostics` | Crash reporting, profiling contracts, logs, captures, and diagnostic data surfaces. |
| `Engine/src/Engine/Automation` (planned; absent until a Phase 13 consumer) | Model-neutral action, transaction, receipt, and workflow contracts. No model orchestration, domain commands, hidden project mutation, or provider policy. |
| `Editor` | Panels, inspectors, viewports, authoring workflows, settings UI, and editor orchestration. It is a client of Engine. |
| `Sandbox` | Public engine API proving ground; no editor-private access. |
| `Tests` | Deterministic contract and integration tests. Tests may consume public/test-facing APIs but must not become production behavior. |
| `Scripts` | Reproducible setup, generation, build, style, smoke, and validation entry points. |
| `.github/workflows` | Hosted verification matching the scripts; do not invent CI-only behavior when a reusable script is practical. |
| `Vendor` | Pinned third-party source. Do not edit casually or admit a dependency without updating `Docs/DEPENDENCIES.md`. |

More detailed engine/editor/sandbox boundaries live in their nearest `OWNERSHIP.md`. When a new top-level module or materially different responsibility is added, update this table, `Docs/README.md`, and the nearest ownership document in the same change.

## Verification

- Follow [Docs/TESTING_STRATEGY.md](Docs/TESTING_STRATEGY.md) for test design and [Docs/VERIFICATION.md](Docs/VERIFICATION.md) for commands/evidence. Use the smallest test tier that exercises the changed behavior plus proportionate regression coverage.
- Tests normally assert public or deliberately test-facing behavior, while implementation knowledge selects fragile boundaries, states, and failure sequences. Generated tests require an invariant or independent oracle, reproducible seed/trace, failure artifact, minimization path, and explicit runtime tier; line coverage is diagnostic, not completion evidence.
- Never delegate tests with only “write tests.” Give the agent the behavior/public contract, implementation/control boundaries, fragile limits, invariant/oracle, generator or corpus distribution, corruption strategy, replay/minimization requirements, tier/budget/sanitizer mode, required commands, and exact platform/backend non-claims.
- For frame pacing or latency work, never accept one hook-local frametime graph as evidence; it can look flat while visible delivery stutters. Carry one frame ID through frame start, input/simulation, render submission, `Present`, GPU completion, and display feedback, and report start-to-start cadence, active work, intentional wait, present cadence, and display cadence separately.
- When a completed feature can be exercised locally, test the new behavior itself rather than relying only on compilation.
- Verification scripts that launch headed child processes must bound each child runtime independently of build time, stream live stdout/stderr while preserving assertion output, and report timeout diagnostics plus verified process-tree cleanup. A cancelled or timed-out hosted run is failed evidence, never a pass.
- For editor-facing, viewport, or input changes, launch the actual current Debug Editor on the exact native backend being claimed and exercise the relevant controls, following [Headed Editor Launch](Docs/AGENT_OPERATIONS.md#headed-editor-launch). Process creation, source inspection, a log marker, a headless smoke, or a screenshot alone cannot prove interaction. If interaction is a completion gate and cannot be automated, leave the claim unchecked and give the user the smallest manual gate. When the user asks to open the engine, open the running Editor.
- For platform/backend claims, run that backend. If local hardware is unavailable and the repository has matching hosted CI, push the scoped change and use the completed job as evidence.
- Agent reports, source inspection, successful compilation, and a matching log marker are not substitutes for the required runtime behavior.
- Report verification that could not be performed and the reason.

## Roadmap Integrity

- In `PLAN.md`, `[x]` means the exact behavior written on that line is implemented, integrated into its real workflow, and verified. Compilation alone is not enough for a runtime or editor-facing feature.
- Never check an item whose delivered artifact is only a stub, placeholder, skeleton, plan, scaffold, interface, or unused implementation. Put foundations in current-state prose and keep the behavioral item unchecked.
- Before changing a roadmap checkbox, update current-state prose, add or identify focused verification, run `Scripts/CheckCodeStyle`, and confirm the checked wording does not overstate platform, backend, device, or workflow coverage.
- Phase completion means every required item and exit criterion is demonstrably met. A phase may have useful checked foundations without being complete.
- Reordering roadmap items is allowed; record the new order and the reason in `PLAN.md`.

## Agentic Workflow

These rules apply to every agent. Tool names, models, and usage meters differ per tool and live only in [Agent Tools](#agent-tools). "Root" is the session talking to the user; an "owner" is the agent it assigns a slice to.

### Choosing And Preparing Work

- To continue the roadmap, take the work that moves the goal most, normally near the first unchecked `PLAN.md` item. Combine small prerequisites with the feature that uses them when that gives a visible result sooner.
- Work on what the available machine can verify. Skip platform items it cannot run, leave them unchecked, and never treat cross-generation, source inspection, or a zero-step CI job as platform evidence.
- Evaluate architecture and roadmap integrity before implementation. If the next item depends on missing infrastructure, document and schedule the prerequisite first; do not build dependent behavior on an implicit subsystem.
- Size a slice so one owner can finish and verify it. Split it when it holds several large independent mechanisms.
- For medium/large work at synchronization, serialization, migration, native-boundary, or persistence risk, the owner must finish one read-only feasibility gate before editing: identify the exact control/publication boundaries, resolve any token/state/order dependency that could invalidate the proposed split, and name the canonical local build plus focused test commands from `Docs/VERIFICATION.md`/`Scripts`. Do not probe an unrelated build system such as CMake when the repository documents Premake/MSBuild or GMake entry points. If feasibility exposes a contradiction, report it before generating and reverting a substantial patch.
- When a missing prerequisite appears, build the smallest version the feature needs. Give it its own slice only when it is large.
- Roadmap-continuation requests authorize staging the scoped changes, committing on the current branch, pushing to the configured remote, monitoring resulting CI, and fixing/retrying in-scope failures. They do not authorize unrelated changes, destructive history edits, releases, or deployment outside existing CI.

### Gates And Shared Hardware

- Surface a genuine operator, approval, hardware, account, or external-service gate as an actionable handoff. First finish every safe agent-owned preparation. Then state in the same turn the one missing capability or decision, the exact numbered user steps, what must remain unchanged, how success/failure is recognized, and what the agent resumes afterward. If the remaining action is locally executable within existing authority, do it and continue.
- Batch privileged work into one desktop authentication, never one prompt per command, following [Desktop Authentication](Docs/AGENT_OPERATIONS.md#desktop-authentication).
- Fetch and compare with `origin/main` before starting work: this repository is developed on more than one PC.
- Never run two native graphics processes on one display GPU at once. Preflight VRAM first, and treat allocation or device-creation failure as stop-and-diagnose; see [Shared Display GPU](Docs/AGENT_OPERATIONS.md#shared-display-gpu).
- On Linux, open the Editor only through `Scripts/LaunchHeadedEditor.sh` ([details](Docs/AGENT_OPERATIONS.md#linux-workstation)). Change live Editor state through typed commands, not synthetic input, and do not build or test while the user has the Editor open ([details](Docs/AGENT_OPERATIONS.md#live-editor-state-and-tests)).
- The user works on this PC. An automated run must never take keyboard focus or cover the user's window; do not launch one that does. While the user plays a game or is in VR, graphics tests still run (user, 2026-12-24); only timings wait, because the game distorts them. Build at below-normal priority meanwhile.

### Delegation

- Root owns human intent, product and architecture coherence, scope, assignment boundaries, conflict resolution, final acceptance evidence, and durable handoff. It controls the ideas and evidence, not every generated line.
- Each coherent vertical slice has one persistent owner. It implements, runs focused verification, investigates failures, and reports. Start it with fresh scoped context, not the complete parent history, and do not duplicate its research locally.
- An incomplete owner gets at most one consolidated correction. If that is impossible, choose exactly one recovery path: one narrowly scoped replacement, or the no-agent path in Agent Tools. Never run parallel finishers over one patch, and never replace a healthy owner because it is slow.
- Add another agent only for disjoint implementation, an independently valuable specialist audit, contradictory evidence, or a user-requested review. Concurrency is never a quota. Prefer reviewing concrete work over auditing hypothetical choices.
- Give each agent the smallest sufficient context: the relevant `PLAN.md` item, architecture contract, nearest `OWNERSHIP.md`, source files, required verification, known non-goals, and forbidden paths.
- An owner reports the mechanism and data/control flow, preserved invariants, rejected alternatives, tests/captures/benchmarks actually run, remaining uncertainty or blocked evidence, and files changed. Raw transcripts and full build/test logs go under ignored `output/`.
- Parallel agents must not edit the same files, own the same decision, or run generators, compilers, formatters, or tests that write the same build/output tree.
- Waiting on an owner is event-driven: send one start update, then stay silent until completion, failure, or a decision-relevant event. A user message does not stop the owner. A user correction supersedes only the affected work; redirect that and leave unrelated completed work alone.
- Root inspects source where outputs conflict, behavior and explanation disagree, verification fails or is incomplete, or a high-risk boundary is touched. Exhaustive second-pass reading is not the default acceptance gate.

### Cost Control

- Model allowance is a finite engineering resource. Read the usage meter for your tool at the start of medium/large work, after each coherent slice, and before starting another, and report its sampled time. Never substitute goal, raw, or cached token totals for the meter, and never call it unavailable without running it and recording the exact failure.
- At 10% remaining, start no large slice and no optional reviewer. At 6%, begin no new slice: finish only the current atomic verification/documentation/commit boundary. At 3%, stop implementation, end optional agents, refresh `HANDOFF.md`, preserve the working tree, and return control unless the user explicitly authorizes a named bounded action.
- As a guide, a slice takes about eight root resumptions and twelve root tool calls. Well past that, consolidate, refresh `HANDOFF.md`, and compact instead of widening the investigation.
- Work in milestones: one batched discovery read, one owner assignment, one batched review, at most one consolidated correction, one consolidated verification, one commit/handoff batch. Combine independent reads and status checks. Prefer one reviewable patch per mechanism over file-by-file patches with a test after each.
- Read a document once per task and again after compaction only if you need it.
- At root context >=100k tokens or after two to three slices, commit the coherent slice, refresh `HANDOFF.md`, and compact. If the next sample is still >=100k, root only orchestrates, with at most four exchanges per slice. Never checkpoint mid-edit, mid-test, or while an owner is running.
- A make-then-revert loop is failed workflow evidence even when the final tree is clean. Record the reason, the churn, and the useful finding, then resume the same owner with one corrected mechanism.

### Verification, Commits, And CI

- Review the completed patch and its evidence before starting the shared build, send any consolidated correction first, then run one shared verification pass over the final source. Repeat research, audit, build, or test only for a concrete contradiction, missing required evidence, a high-risk boundary, or an integration failure.
- Focused tests run when they prove the changed behavior; shared builds, generators, formatters, and broad regression suites wait for coherent integration milestones. For a long process, send one start update and wait for exit, failure, or decision evidence. Never terminate a generator or compiler mid-write.
- Amortizing a build never amortizes evidence. Every slice needs its own focused behavior test or capture and independently supportable roadmap wording. If the consolidated build or a focused test fails, isolate the responsible slice and fix or remove it from the batch without checking it off; do not weaken tests or hold unrelated verified slices hostage.
- Prefer separate commits per independently reviewable slice after the integrated batch passes, followed by a documentation/checkmark commit when hosted evidence is required. A single commit is acceptable when the slices form one atomic contract, but the handoff must still report each slice's evidence separately.
- Push after each locally accepted implementation slice, never documentation alone merely to start CI. Query CI once per push and do not poll; see [Pushing And Hosted CI](Docs/AGENT_OPERATIONS.md#pushing-and-hosted-ci).
- Hosted CI is an acceptance and unavailable-platform qualification gate, not the edit-test-debug loop. Finish every correction and all evidence the current host can exercise before one push of the completed slice; never push intermediate debug states merely to compile them remotely.
- If that hosted run fails, inspect all failed jobs together and classify each as changed-slice, platform-only, infrastructure, or pre-existing regression. Fix everything locally reproducible, rerun the consolidated local pass, then make one corrective batch push. Another hosted rerun needs a recorded unresolved fact that only a locally unavailable platform/backend can answer.
- Before handoff, confirm the tree has no accidental generated files and every durable decision is in the right document. Telemetry to record: [Handoff Telemetry](Docs/AGENT_OPERATIONS.md#handoff-telemetry).

## Agent Tools

Follow only your own column.

| Need | Codex | Claude Code |
| --- | --- | --- |
| Slice owner | Native custom agent `terra_medium`, defined in `$CODEX_HOME/agents/terra_medium.toml` (`~/.codex`, or an alternate account such as `~/.codex_1`). Selecting only the model `gpt-5.6-terra` omits its instructions; do not use generic, default, worker, or inherited agents while it is available. | Agent tool, `general-purpose`, `model: "sonnet"`. |
| Hard diagnosis, geometry, reverse engineering, new measurement design | `terra_medium` | `model: "opus"` |
| Mechanical lookups, reruns, counts | `terra_medium`, only if worth an agent | `model: "haiku"`, about 20 calls |
| Wait for / correct an owner | One longest practical `wait_agent` / `followup_task` | Automatic completion notification / `SendMessage` |
| Batch independent calls | One `functions.exec` | Parallel tool calls in one message |
| Usage meter | `Scripts/GetCodexAllowance.ps1`, or `.py` on Linux; `remainingPercent` is the stop-floor value. It selects the current thread's rollout by `$env:CODEX_THREAD_ID`; never pick the newest rollout by modification time. | `get_usage`; use the lower of the 5-hour and weekly remaining values |
| No agent available | Use the direct fallback below; if that also fails, root continues and reports that routing is unavailable | Stop and tell the user; the main session does not take over implementation |

Codex direct fallback: follow [Codex Direct Fallback](Docs/AGENT_OPERATIONS.md#codex-direct-fallback). A bare `codex exec resume` may switch model. Root runs the shared build, because that sandbox hits a proven MSBuild `Path`/`PATH` failure.

## Renderer Portability

- Read [Docs/Architecture/RENDERER_CAPABILITY_CONTRACT.md](Docs/Architecture/RENDERER_CAPABILITY_CONTRACT.md) and, for macOS, [Docs/Architecture/MACOS_RENDERER_BACKEND_DECISION.md](Docs/Architecture/MACOS_RENDERER_BACKEND_DECISION.md). Keep portable consumers on `Engine::RHI`; NVRHI remains the implementation backend. Native WSI/ImGui and documented RHI escape hatches may consume handles from the NVRHI-owned device/queues but must not become a parallel scene renderer.
- Select/fallback before device creation, report the backend actually running, and preserve multi-vendor/multi-device behavior through capability selection rather than vendor identity or unconditional optional extensions.

## Physics Authority And Research

- Read [Docs/Architecture/PHYSICS_ARCHITECTURE_AND_RESEARCH.md](Docs/Architecture/PHYSICS_ARCHITECTURE_AND_RESEARCH.md) before physics/deformation work. No backend is admitted: build the engine contract/harness, then bake off Box3D (architecture fit, with alpha risk) against Jolt (maturity control) without dismissing either.
- CPU fixed-step state is gameplay authority. GPU/FEM/PD/IPC/ABD/CUDA/RT paths are measured capability-gated visual, hero, or offline candidates with portable fallbacks; never assume free queue overlap or silently publish them into gameplay/network/save authority.

## Terrain Authority And Research

- Read [Docs/Architecture/TERRAIN_ARCHITECTURE_AND_RESEARCH.md](Docs/Architecture/TERRAIN_ARCHITECTURE_AND_RESEARCH.md). Sources are project-selectable and emit canonical versioned artifacts; no procedural/infinite/heightfield profile is universal. Terrain Diffusion remains an optional measured offline/async candidate and may not admit PyTorch/CUDA/models/services without its bake-off and dependency update.

## Water Authority And Research

- Read [Docs/Architecture/WATER_ARCHITECTURE_AND_RESEARCH.md](Docs/Architecture/WATER_ARCHITECTURE_AND_RESEARCH.md) before water rendering, simulation, buoyancy, shoreline, wake, foam, or underwater work. Large deep water, bounded interactive zones, authored breakers/waterfalls, and sparse secondary effects are distinct representations. CPU fixed-tick queries are gameplay/physics authority; GPU water remains visual unless a later explicit capability contract promotes it.

## AI And Automation Authority

- Read [Docs/Architecture/AI_AUTOMATION_ARCHITECTURE.md](Docs/Architecture/AI_AUTOMATION_ARCHITECTURE.md) before agent/product-AI work. Repository agents and optional product AI are separate; product AI has no source/filesystem authority and supported workflows retain deterministic model-free commands.
- Do not add generic Automation/provider infrastructure before a Phase 13 consumer proves the boundary. Commands, permissions, effect semantics, validation, receipts, and risk-proportionate source review precede provider orchestration.

## Documentation Maintenance

- Keep current behavior/order/evidence in `PLAN.md`; architecture decisions in the relevant contract/ADR; dependencies in `Docs/DEPENDENCIES.md`; product/UI rules in `PRODUCT.md`, `DESIGN.md`, or `Docs/EDITOR_UI_REVIEW.md`; and scope in the nearest `OWNERSHIP.md` plus this map.
- Catalog every new Markdown file in `Docs/README.md` and every architecture document in `Docs/Architecture/README.md`. Keep each fact in one authority and link elsewhere rather than duplicating versions, status, or order.
- Update `AGENTS.md` whenever this recovery/workflow contract becomes incomplete. A new chat or different AI must recover the project without chat memory.
