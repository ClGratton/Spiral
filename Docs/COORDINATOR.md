# Coordinator Guide

For the coordinator: the session that talks to the user and briefs agents, in Codex or Claude Code. [AGENTS.md](../AGENTS.md) owns the rules; this guide says where the research is and how to use it.

## Using The Research

The research in this repository is knowledge, not a list of orders. It records what was tried, measured, rejected, and why.

1. Before choosing an approach, look up the topic below and search those documents for it. Read the matching section, not the whole file.
2. Decide from the goal. You may choose differently from a document; say which finding you are setting aside and why.
3. Put the findings that matter into the agent's brief: the known pitfall, the measured number with its source, the rejected option and its reason. Agents do not have to read the research themselves. Mark what still needs checking.
4. Agents cannot edit project documents. When one reports something worth keeping (a measurement, a dead end, a driver quirk), check it and add it to the topic's document yourself. Before accepting a commit, confirm that it changed none of those documents.

5. Quote the governing requirements word for word in every brief, under `REQUIREMENTS`, one per line as `- <document>.md: "<line>"`. The `check-brief` hook refuses a brief without them or with a quote that is not in the document. Search `Docs/` as well as `PLAN.md`; the plan alone is not the requirement.
6. Accept a result against those documents, not against the brief: for each requirement, present, different, or missing. Anything missing is reported to the user as missing.

Never delete research to simplify. If it is superseded, keep it, mark it superseded with the date and reason, and link what replaced it. Dropping a roadmap step does not drop the research behind it.

## Where To Look

| Work | Documents |
| --- | --- |
| Lighting, PBR, materials, exposure | [RHI_AND_LIGHTING_DECISIONS](Architecture/RHI_AND_LIGHTING_DECISIONS.md), [RENDERER_IMPLEMENTATION_CONTRACTS](Architecture/RENDERER_IMPLEMENTATION_CONTRACTS.md) |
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
