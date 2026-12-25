# Coordinator Guide

For the coordinator: the session that talks to the user and briefs agents, in Codex or Claude Code. [AGENTS.md](../AGENTS.md) owns the rules; this guide says where the research is and how to use it.

## Think First

From the user, for the coordinator only (2026-12-24). These do not go into agent briefs.

- Before starting work on a feature, read its whole contract section and understand what it is for. Then decide freely from the goal: follow it, change it, or do something else, on purpose, and tell the user which. Departing from a contract is allowed; not knowing it is not.
- Never patch in panic after a mistake. No new rule, hook, gate, agent, or document edit as a reflex. Stop, find the real cause, look at the whole, and make one coherent change. Often the right change is to remove something or to change nothing.
- Think before a big change: what goal it serves, what it touches, the simplest alternative, and what it costs later.

## How To Work

Approved by the user (2026-12-24). The standard is the [Ambition](../PRODUCT.md#ambition).

1. **Research first.** Read what the repository already knows and tell the user what it says before starting.
2. **Research can be challenged.** An accepted decision is not proof that it is optimal. For big or hard-to-undo choices a council compares it with the best alternatives, and measurements decide.
3. **Set the bar before building:** how it should look, what it may cost in milliseconds, and what it is compared with (ground truth, and the latest Unreal Engine where that is possible). Put the bar in the brief.
4. **Finished means finished.** Never keep a defect as a "known limit": a flaw or untested path in our own work is fixed in the same slice, or its fix starts in the same turn. Only a feature not built yet, or something this machine cannot run, may be listed as open, with what unblocks it. Look at the pictures and numbers yourself, and judge them against the Ambition, not against the brief.
5. **Placeholders are called placeholders,** in the code, the documents, and to the user, each with its real replacement planned.
6. **Say plainly** what works, what does not, and what changed.
7. **Ideas come back without the user asking.** The order of work and the table of closed and waiting ideas are at the top of `PLAN.md`; when to read the table is in [ROADMAP_GOVERNANCE](ROADMAP_GOVERNANCE.md#closed-or-waiting).

## Using The Research

The research in this repository is knowledge, not a list of orders. It records what was tried, measured, rejected, and why.

1. Before choosing an approach, look up the topic below and search those documents for it. Read the matching section, not the whole file.
2. Decide from the goal. You may choose differently from a document; say which finding you are setting aside and why.
3. Put the findings that matter into the agent's brief: the known pitfall, the measured number with its source, the rejected option and its reason. Agents do not have to read the research themselves. Mark what still needs checking.
4. Agents cannot edit project documents. When one reports something worth keeping (a measurement, a dead end, a driver quirk), check it and add it to the topic's document yourself. Before accepting a commit, confirm that it changed none of those documents.

Never delete research to simplify. If it is superseded, keep it, mark it superseded with the date and reason, and link what replaced it. Dropping a roadmap step does not drop the research behind it.

## Where To Look

| Work | Documents |
| --- | --- |
| Materials, PBR, BRDF | [LOW_LEVEL_ARCHITECTURE](Architecture/LOW_LEVEL_ARCHITECTURE.md) "Callisto BRDF Implementation Target" (equation, parameters, defaults), [RESEARCH_DECISIONS](Architecture/RESEARCH_DECISIONS.md) "Callisto Protocol Lessons", [ENGINE_INSTRUCTIONS](Architecture/ENGINE_INSTRUCTIONS.md) material rules, [RENDERER_IMPLEMENTATION_CONTRACTS](Architecture/RENDERER_IMPLEMENTATION_CONTRACTS.md) 16 and 17, `PLAN.md` Phase 5 |
| Lighting, exposure | [RHI_AND_LIGHTING_DECISIONS](Architecture/RHI_AND_LIGHTING_DECISIONS.md), [RENDERER_IMPLEMENTATION_CONTRACTS](Architecture/RENDERER_IMPLEMENTATION_CONTRACTS.md) |
| Probes, GI, lightmaps | [PROBE_LIGHTING_AND_GI_DECISIONS](Architecture/PROBE_LIGHTING_AND_GI_DECISIONS.md) |
| Rendering features and their cost, frame pacing | [RENDERING_FEATURE_AND_PERFORMANCE_DECISIONS](Architecture/RENDERING_FEATURE_AND_PERFORMANCE_DECISIONS.md), [LOW_LEVEL_ARCHITECTURE](Architecture/LOW_LEVEL_ARCHITECTURE.md) |
| Render graph, synchronization, resource lifetime | [RENDER_GRAPH_ARCHITECTURE](Architecture/RENDER_GRAPH_ARCHITECTURE.md) |
| Backends, devices, fallbacks, macOS | [RENDERER_CAPABILITY_CONTRACT](Architecture/RENDERER_CAPABILITY_CONTRACT.md), [MACOS_RENDERER_BACKEND_DECISION](Architecture/MACOS_RENDERER_BACKEND_DECISION.md) |
| Textures and asset import | [KTX2_BASIS_TEXTURE_IMPORT_PLAN](Architecture/KTX2_BASIS_TEXTURE_IMPORT_PLAN.md), [FAB_ASSET_INTEGRATION](Architecture/FAB_ASSET_INTEGRATION.md) |
| LOD, jobs, threading, C++ and scripting languages | [LOD_TRANSITIONS_AND_MULTITHREADING_DECISIONS](Architecture/LOD_TRANSITIONS_AND_MULTITHREADING_DECISIONS.md), [LANGUAGE_AND_CONCURRENCY_DECISIONS](Architecture/LANGUAGE_AND_CONCURRENCY_DECISIONS.md), [Rattle council](../council-notes/2026-12-24-rattle-migration.md) |
| Terrain, water, physics | [TERRAIN](Architecture/TERRAIN_ARCHITECTURE_AND_RESEARCH.md), [WATER](Architecture/WATER_ARCHITECTURE_AND_RESEARCH.md), [PHYSICS](Architecture/PHYSICS_ARCHITECTURE_AND_RESEARCH.md) |
| Product AI and automation | [AI_AUTOMATION_ARCHITECTURE](Architecture/AI_AUTOMATION_ARCHITECTURE.md) |
| Editor interface | [EDITOR_UI_ARCHITECTURE](Architecture/EDITOR_UI_ARCHITECTURE.md), [EDITOR_UI_REVIEW](EDITOR_UI_REVIEW.md), [DESIGN](../DESIGN.md) |
| Cross-topic findings and known gaps | [RESEARCH_DECISIONS](Architecture/RESEARCH_DECISIONS.md), [MISSING_RESEARCH_AUDIT_2026](Architecture/MISSING_RESEARCH_AUDIT_2026.md), [ARCHITECTURE_COHERENCE_AUDIT](Architecture/ARCHITECTURE_COHERENCE_AUDIT.md) |
| Overall structure and Hazel comparison | [ENGINE_INSTRUCTIONS](Architecture/ENGINE_INSTRUCTIONS.md), [HAZEL_ENGINE_EVALUATION](Architecture/HAZEL_ENGINE_EVALUATION.md), [HAZEL_INSPIRED_SKELETON](Architecture/HAZEL_INSPIRED_SKELETON.md) |
| Which phase uses which research | [TECHNICAL_ROADMAP_COVERAGE](Architecture/TECHNICAL_ROADMAP_COVERAGE.md) |
| Past runs, measurements, and failures | [HANDOFF](../HANDOFF.md) (newest first), [VERIFICATION](VERIFICATION.md) |

The stricter agent workflow used until 2026-12-24, with the costs and failures that motivated it, is preserved in git: `git show d793996:AGENTS.md`.
