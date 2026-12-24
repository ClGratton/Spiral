# Memoria importata da Codex (2026-09-27)
Contesto storico: verifica lo stato attuale prima di riusarlo.

# Task Group: C:\Users\cla20\Documents\Game Engine frametime policy and research/audit workflow
scope: Project-default Smooth Frametime policy and efficient independent engine research/audits.
applies_to: cwd=C:\Users\cla20\Documents\Game Engine; reuse_rule=apply as project-policy guidance; recheck source and runtime behavior before making implementation or performance claims

## Task 1: Smooth Frametime policy and bounded engine research/audits
### rollout_summary_files
- No rollout summary is currently retained; supported by `extensions/ad_hoc/notes/20260713-114321-game-engine-frametime-and-token-efficiency.md`.
### keywords
- Smooth Frametime, responsive, competitive, esports, VSync, VRR, tearing, frame-delivery replacement, maximum frames in flight, Terra-class subagents

## Reusable knowledge
- Keep `Smooth Frametime` opt-in. The engine default is a responsive, competitive/esports-oriented policy with no artificial smoothing cap, delay, or deliberate render-result discard.
- Store a project default and allow a runtime game-settings override. Keep smoothing separate from VSync/VRR/tearing, frame-delivery replacement/drop behavior, maximum frames in flight, fixed simulation cadence, and portable/vendor latency modes.
- For independent engine research and audits, use bounded Terra-class subagents for independent concerns, then reconcile concise findings; minimize repeated file dumps, redundant explanations, and status chatter.
