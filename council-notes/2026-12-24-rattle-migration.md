# Council: migrate most of the engine to Rattle?

Question as asked: "run council from our skill to see if migrating wmost of codebase to Rattle could help us in the rlong run"

Route: quick, stopped after 3 unanimous advisors (reviewer and chair not run).

## Brief

Goal: decide whether migrating most of this codebase to Rattle would help the project in the long run.

The project is a game engine and editor in C++: about 50,000 lines of C++ source and headers in Engine, Editor, Sandbox and Tests, about 56,600 lines of project code in total. It is under active development, largely written by AI agents, with a long unfinished roadmap (rendering, terrain, water, physics). Rattle is a Rust-like, dependently typed language released by Anthropic in December 2026.

Proposition: migrate most of the C++ codebase to Rattle.

Constraints: limited AI credits. Windows with D3D12 and Vulkan, and Linux with Vulkan, are both in use.

Claim (untested): a migration would help in the long run.
Unknown: Rattle's future support, targets and roadmap. Which engine defects cost the most time today.

## Dossier

FACTS (engine):
- About half the Engine and Editor code (25,000 lines) is in files that mention NVRHI, D3D12, Vulkan, ImGui or GLFW [measured, text match]
- Vendored dependencies: NVRHI, ImGui, GLFW, Slang, DXC, DirectX-Headers, Vulkan-Headers, KTX-Software, cgltf [code path: Vendor]. NVRHI and ImGui have C++ APIs; GLFW, Vulkan and cgltf have C APIs [general knowledge]
- Jobs, serialization, asset import, render-graph compilation and math are separate directories with documented ownership boundaries [code path: AGENTS.md]
- A deterministic test suite exists; Tests/src/EngineTests.cpp has 9,741 lines [measured]

FACTS (Rattle, doc https://github.com/anthropics/rattle/):
- README: "Research preview. Not maintained and not accepting contributions."
- README says not to use it for production; it is not security audited
- Supports only x86-64 Linux without glibc; more targets are stated as future work, with no date
- Calls to C take their declared contract as an axiom; no C++ interop is documented
- No GPU support stated; debugger and IDE not stated; no package registry; assumes Bazel
- Purpose: contracts proved down to x86 bytes; motivated by LLMs writing most code
- Trusted, not proved: the frontend and the Rust toolchain used for bootstrapping
- Aims, not measurements: debug builds 10x faster than Rust, under 100 ms incremental builds
- Demos: verified zlib ("about 1.5x as fast as libdeflate", marked preliminary), ray tracer with SIMD and threads, expression compiler
- Adoption from Rust crates is listed as an open question
- License Apache-2.0; one commit; released 17 December 2026 [news snippet]

PRIOR ART: one third-party build guide reports a bootstrap of about 2 h 36 min on 32 vCPUs and one failed theorem check [snippet only, unverified]. No game engine or C++ port found.

OPEN QUESTIONS: future maintenance, Windows support, real compile times, proof effort per line.

## Advisor answers (Sonnet; judged only from the brief and dossier)

### A: skeptic
POSITION: NO-GO, 99%. Rattle cannot currently build or run this engine on the targets it uses.
- Targets only x86-64 Linux without glibc; Windows has no date. D3D12 is impossible there, and Vulkan drivers normally arrive through a glibc-linked loader (general knowledge).
- NVRHI and ImGui are C++, with no documented interop, so about half the Engine/Editor code would need C shims or replacements. C calls are axioms, so proofs stop at that boundary.
- The long-run benefit is untested, while the README says unmaintained and not for production.
AGAINST: Agents writing most code need machine-checked contracts, and porting before terrain, water and physics exist is cheapest; Apache-2.0 permits forking.
WOULD FLIP: A maintained Rattle demonstrating D3D12 and Vulkan rendering on Windows and Linux.

### B: architect
POSITION: NO-GO, 97%. Do not migrate most of the C++ codebase to Rattle.
- A migration would strand Windows/D3D12 and leave no stated route to Vulkan.
- Graphics, UI and window APIs touch about half of Engine and Editor; proofs stop at those boundaries.
- Every future terrain, water and physics feature would depend on an unmaintained research preview.
AGAINST: Proofs could make jobs, serialization and math contracts durable, and porting only grows costlier.
WOULD FLIP: A maintained Rattle with Windows, GPU and C++ interop, plus a trial module at affordable proof cost.

### C: executor
POSITION: NO-GO, 93%. It cannot currently build this engine on Windows or talk to its C++ GPU libraries.
- Same platform, interop and maintenance facts; a bad bet on limited credits.
AGAINST: Jobs, math and serialization are separable, and proofs could suit AI-written code.
WOULD FLIP: A dated, maintained release showing Windows support and a working Vulkan/C++ call path. Cheapest check: re-read the README.

## Outcome

Unanimous NO-GO. Peer review and chairman were skipped to save credits, so this is an incomplete council run by the skill's own rules.
