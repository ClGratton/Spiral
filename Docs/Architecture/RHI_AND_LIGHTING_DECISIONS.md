# RHI And Lighting Decisions

Status: Draft v0.1
Date: 2026-07-06

Purpose: choose the first real rendering abstraction layer and define support for daylight cycles, sun/sky, baked lighting, and time-of-day global illumination.

Probe lighting, Detroit: Become Human lessons, screen-space GI/AO, and static/dynamic GI consistency are specified in [PROBE_LIGHTING_AND_GI_DECISIONS.md](PROBE_LIGHTING_AND_GI_DECISIONS.md).
Cross-adapter capability negotiation, shader portability, descriptor fallback, and qualification levels are specified in [RENDERER_CAPABILITY_CONTRACT.md](RENDERER_CAPABILITY_CONTRACT.md).
Frame-graph state, barrier authority, execution, and GPU retirement are specified in [RENDER_GRAPH_ARCHITECTURE.md](RENDER_GRAPH_ARCHITECTURE.md).

## Short Decisions

1. **Use NVRHI for the first implementation backend**, wrapped by our own thin engine RHI facade.
2. **Keep NRI as the likely second backend / advanced backend**, especially for lower-level control, broader Vulkan-like platforms, and manual barrier experiments.
3. **Do not use bgfx for the main renderer.** It is excellent for broad portability and tools, but too high-level/general for this engine's bindless, visibility-buffer, RT, meshlet, and render-graph direction.
4. **Support daylight cycles as a first-class engine feature.**
5. **Use dynamic direct sun/moon lighting plus time-keyed probe/lightmap/static indirect lighting**, not fully static lightmaps for a moving sun.
6. **Choose baked lighting samples adaptively by lighting-error**, not by equal time spacing.
7. **Keep backend escape hatches for Work Graphs, device-generated commands, SER, Cooperative Vector, DGF, CLAS, and optional neural/RT SDKs**, but do not make any of them a v0 requirement.

## Rendering Abstraction Choice

### Why Not Write Raw Vulkan/D3D12 First

Raw API work is attractive for total control, but it is the wrong first move for this project.

This engine already has hard problems:

- Visibility buffer.
- Virtual geometry.
- Bindless resources.
- Ray residuals.
- Clustered lighting.
- Material resolve.
- Tooling/automation.
- AI-generated workflows.

Starting with raw Vulkan/D3D12 would make early work fragile. Barriers, queue ownership, resource lifetime, descriptor lifetime, and upload-buffer edge cases would absorb time before the renderer proves its image-quality ideas.

The first backend should give us guardrails while still allowing explicit modern rendering.

## NVRHI

Decision:

```text
NVRHI is the first production prototype backend.
```

Reasons:

- Supports D3D11, D3D12, and Vulkan 1.3.
- Works on Windows x64 and Linux x64/ARM64.
- Tracks resource states and inserts barriers automatically by default.
- Allows automatic barriers to be disabled per command list or temporarily for manual control.
- Tracks resource usage/lifetime and provides deferred safe destruction.
- Has a resource binding model with low runtime overhead.
- Supports graphics, compute, ray tracing, and meshlet pipelines.
- Supports parallel command-list recording and multi-queue rendering.
- Provides validation and resource reflection.
- Is used by multiple NVIDIA RTX SDKs, including RTXGI, RTXDI, RTX Mega Geometry, neural texture compression, and related samples.
- MIT-style permissive license.

Why this fits us:

- The engine needs modern explicit GPU features, but also needs to avoid incoherent barrier/resource bugs while the architecture is still moving.
- NVRHI's safety features are useful for a small team and AI-assisted code.
- We can opt out of automatic barriers in performance-critical sections once the render graph matures.

Risks:

- Platform scope is narrower than bgfx and somewhat narrower than NRI.
- It is NVIDIA-owned, though the API is intended to work across vendors.
- It is higher-level than NRI, so some very custom scheduling may eventually want a thinner backend.

Mitigation:

- Do not expose NVRHI directly through the whole engine.
- Build our own `Engine::RHI` facade over it.
- Keep backend-specific handles isolated.
- Add backend conformance tests early.
- Treat NVRHI automatic barriers as a debug/bootstrap default, not a permanent performance policy.

## NRI

Decision:

```text
NRI is not the first backend, but should be studied and kept as the advanced/portable backend candidate.
```

Reasons to like NRI:

- Lower-level, thinner abstraction over D3D12 and Vulkan.
- Explicit by design.
- Low overhead.
- Cross-platform/platform-independent goals, AMD/Intel friendly.
- Supports Vulkan, D3D12, D3D11, WebGPU, and Metal through MoltenVK.
- Official samples cover key needs:
  - `BindlessSceneViewer`: bindless GPU-driven rendering.
  - `AsyncCompute`: parallel graphics/compute work.
  - `MultiThreading`: multithreaded command recording.
  - `RayTracingBoxes` / `RayTracingTriangle`: ray tracing.
  - `DescriptorHeapIndexing`: dynamic descriptor heap indexing.

Why not first:

- It intentionally does not do hidden management.
- Its README explicitly says automatic barriers are better handled in a higher-level abstraction.
- This means our render graph/resource lifetime layer must be correct earlier.

Use NRI when:

- The render graph is mature.
- We want more direct scheduling/resource control.
- We want to target broader Vulkan-like platform experiments.
- We are ready to handle barrier/lifetime policy ourselves.

## bgfx

Decision:

```text
Do not use bgfx for the main renderer.
```

Reasons:

- bgfx has excellent platform reach: D3D11/12, Metal, OpenGL, OpenGL ES, Vulkan, WebGL, WebGPU, and many OS targets.
- It is permissively licensed.
- It is good for tools, simple viewers, debug utilities, or secondary lightweight renderers.

But it does not fit the main renderer because:

- This engine needs deep control over bindless resources, visibility buffers, meshlets, ray tracing, async compute, custom barriers, and render-graph scheduling.
- The core renderer is not a generic "draw stuff cross-platform" problem.
- bgfx's abstraction would likely fight the exact low-level architecture that differentiates the engine.

Possible use:

- Asset preview tools.
- Tiny launcher/diagnostic UI.
- Offline utilities that need broad platform display.

## Engine-Owned RHI Facade

The engine should not become "an NVRHI engine."

Add an engine-owned RHI layer:

```text
Engine::RHI
  Device
  Queue
  CommandList
  Buffer
  Texture
  Sampler
  DescriptorTable
  Pipeline
  RayTracingPipeline
  AccelerationStructure
  QueryPool
```

Backend plan:

```text
Backend 1: NVRHI
Backend 2: NRI or custom Vulkan/D3D12
Backend 3: platform-specific backend only if a shipping target requires it
```

Rules:

- Renderer code depends on `Engine::RHI`, not directly on NVRHI.
- Backend-native handles may be exposed only through explicit escape hatches.
- Render graph owns high-level resource state policy.
- NVRHI automatic barriers are allowed early; render graph validation must still model intended states.
- Once render graph matures, performance-critical passes can opt into manual barriers.

The graph-owned command-list mode is selected for the whole recording lifetime. Validated automatic barriers and explicit graph-derived barriers may be separate backend modes, but they must not be mixed ambiguously for the same graph-owned resources. Imported-resource states and cross-queue synchronization are always explicit graph contracts.

### Native Device And Presentation Ownership

NVRHI's Vulkan API consumes an application-created `VkInstance`, `VkPhysicalDevice`, `VkDevice`, and queues through `nvrhi::vulkan::DeviceDesc`; `nvrhi::vulkan::createDevice` then returns the NVRHI device used by renderer resources and command submission. Engine creation of those native bootstrap objects is therefore part of the NVRHI integration, not a competing raw-Vulkan renderer. The D3D12 integration follows the same pattern: the engine creates the native platform objects and wraps them with NVRHI.

Window-system presentation remains an explicit native escape hatch. The engine owns the DXGI/Vulkan swapchain, acquire/present synchronization, and timing because NVRHI does not own presentation. Dear ImGui may consume the native device, queue, render-pass, and descriptor handles through its official backend because it has no NVRHI renderer backend. These native bridges must stop at presentation and editor UI.

The current Vulkan path implements an NVRHI-backed `Engine::RHI::Device` for scene buffers, RGBA8/depth textures, clear/transitions, command submission, uploads, staging readback, markers, GPU-safe retirement, reflected SPIR-V pipeline consumption, constant updates, and indexed offscreen/viewport draws. `NVRHIVulkanViewportSceneRenderer` consumes the immutable Scene snapshot and records only `Engine::RHI` commands into renderer-owned outputs; the native Vulkan bridge remains limited to presentation and ImGui output handoff. It creates neither a second `VkDevice` nor raw Vulkan Scene commands. This is current named-device Scene/presentation evidence, not production-device breadth, a generalized mesh/material asset path, native placement/aliasing, or proof of macOS/Apple Silicon production conformance. The D3D12 implementation still has different native internals behind the same facade; shared NVRHI resource/command behavior remains a future convergence decision rather than a completed portability claim.

The portable graphics-pipeline contract currently admits one interleaved per-vertex stream at input slot zero. `PipelineDescription::VertexStrideBytes` is the exact stride of that stream: it must be zero only when the vertex-input list is empty, and every nonempty attribute must use an admitted portable format, avoid offset-plus-width overflow, and end within the declared stride. The current cross-backend format set is `R32G32Float` and `R32G32B32Float`; multi-slot and instanced layouts remain unsupported until a real consumer and capability contract require them. Vulkan forwards the explicit stride to every NVRHI attribute and does not constrain the attribute count; D3D12 keeps its native input layout and buffer-view stride, but an exact-stride mismatch at slot-zero binding invalidates the binding and prevents the draw. This bootstrap interleaved layout does not replace the longer-term separate-stream geometry direction in [LOW_LEVEL_ARCHITECTURE.md](LOW_LEVEL_ARCHITECTURE.md).

Vulkan completion tokens are device-local monotonic submission identities. The adapter retains native queue/submission/timestamp state only for the live suffix after one scalar compacted terminal prefix. Before issuing later work, and after an explicit device-idle wait, it observes the next contiguous prefix entry in order; normal compaction is nonblocking, and an incomplete or invalid entry stops it even when later queues have completed out of order. Timestamp queries are completed or failed and retired before terminal publication. The first terminal publication performs the existing one-shot NVRHI garbage collection, after which successful entries are implicit in the prefix and failed IDs remain explicit. Consequently every issued same-device token remains queryable/waitable as exactly `Complete` or `Failed` and remains valid as a dependency for the device lifetime, while compacted terminal dependencies require no native queue handle or GPU wait. Future/unissued and foreign-device tokens remain invalid. `VulkanCompletionHistoryV1` reports issued, compacted, live, failed, and incomplete CPU-authority counts at sparse power-of-two compaction milestones; it is history-boundedness evidence, not reclaimed-byte or driver-memory attribution.

On macOS, the first implementation path is MoltenVK through this same Vulkan/NVRHI boundary. It is deliberately experimental because NVRHI does not list macOS as an upstream-supported platform. Hosted x86_64 editor presentation is verified; Apple Silicon coverage and production scene-renderer conformance are separate gates. Native Metal remains a future measured alternative rather than a parallel bootstrap renderer. See [MACOS_RENDERER_BACKEND_DECISION.md](MACOS_RENDERER_BACKEND_DECISION.md).

Backend selection happens before native device creation. Strict requests such as the Vulkan render smoke fail if the requested path cannot initialize, while ordinary launches may retain an explicitly supported fallback. Adapter selection is capability-based and must not require an NVIDIA device merely because NVRHI is the first backend.

### Buffer Upload Contract

Immutable GPU buffers use `BufferCpuAccess::None` and declare `BufferUsage::CopyDest` in addition to their consuming usage. They are populated through `Device::UploadBuffer`, which creates a CPU-write staging buffer and records `CommandList::CopyBuffer` on the copy queue.

The initial implementation signals and waits on an engine-owned D3D12 queue fence before the staging resource is released or the destination is used by another queue. The destination is returned to its prior state, currently `Common`, so the first graphics read can use D3D12 common-state promotion. A future asynchronous uploader must retain this explicit fence ownership in the render graph; it must not release staging allocations merely after recording a copy.

### Phase 3D Mesh Artifact Dependency

The current glTF importer validates supported float3-position triangle primitives and writes a schema-2 `.spiralmesh` artifact with source/handle provenance, `PositionNormalColorUV32F` vertices, `UInt32` indices, and source primitive byte ranges. Schema 1 remains a read-only migration input: its old position/color/UV payload receives deterministically derived geometric normals before validation and is never republished as schema 1. The D3D12 and Vulkan viewport renderers resolve `SceneRenderSnapshot` mesh handles and upload the validated artifact through the shared resource cache.

The first renderer-side prerequisite is an immutable `MeshArtifactResolver` catalog. The Editor publishes a copied `AssetRegistry` after initial registry construction, project-load replacement, history restoration, and successful glTF import; Renderer atomically publishes and reads that resolver independently of the immutable Scene snapshot. `Scene` remains stable-handle/transform-only. A resolution failure does not mutate the caller's prior artifact, so a later GPU-resource cache can retain its last valid generation until an explicit replacement policy is implemented. The resolver never reads glTF/cgltf and contains no native GPU types. It is not source-dependency freshness, generic hot reload, GPU residency, or a mesh-resource cache.

The viewport integration consumes that versioned, validated cooked mesh payload with supported primitive topology, explicit vertex/index layout and byte ranges, and asset-handle/source-path provenance. For each immutable snapshot mesh handle, Renderer resolves through the Engine-owned resolver and acquires a bundle only through `MeshGpuResourceCache` on its exact live `Engine::RHI::Device`. Both graph and smoke-only direct-reference recordings bind the same selected bundle/primitive ranges as `UInt32` indexed draws with `BaseVertex = 0`, and bind one per-instance constant buffer. Resolver/cache failure is explicit: it never substitutes a private renderer mesh, and the existing caller clear/last-valid behavior remains the only outcome. Each accepted graph submission retains its exact bundle references and constants alongside the replaceable selected pipeline until every accepted token retires. The cache is cleared only after device idle and retained-frame release, before device destruction/replacement. It must not expose cgltf source objects or native backend resource types to Scene, and it does not define source-dependency freshness, material/texture descriptors, GPU residency/streaming, or a generic asset hot-reload framework. Mesh geometry still uses no general structured-buffer path; the sole admitted fixed structured consumer is the Scene-light payload described below.

The shared `MeshGpuResourceCache` is the narrow resource construction boundary. It accepts one already validated `MeshArtifact` and an exact live `Engine::RHI::Device`, creates immutable `Vertex|CopyDest` and `Index|CopyDest` buffers with `BufferCpuAccess::None`, and uploads through `Device::UploadBuffer`. Its key is the exact live device instance plus a collision-free value identity over the asset handle, lexically normalized source provenance, primitive byte ranges, vertex values, and index values. It safely converts byte ranges to portable per-primitive element ranges; because cooked indices already address the combined vertex buffer, every portable draw range keeps `BaseVertex = 0`. The cache mutates only after both buffers upload. It has a deterministic LRU/generation tie-break; eviction drops cache ownership but does not invalidate an external `Ref` bundle. Because `Device` currently exposes no lifetime-stable cache token, this cache is explicitly cleared before its caller destroys/replaces a device; neither the cache nor an external bundle may outlive that device or cross an address-reused device lifetime. Source freshness, residency, hot reload, descriptors/materials/textures, and viewport binding policy remain outside the cache.

The normal default Editor scene cannot remain a private renderer cube once viewport integration begins. New scenes, loaded projects, and the bounded Vulkan Scene viewport fixture therefore reuse the original engine-owned `Engine/Generated/PrototypeCube.mesh` source identity and one shared registration/store/rollback helper before publishing the copied resolver. The helper invokes the schema-2 constructor, validation, and atomic publication path; its artifact retains explicit normalized face normals in the supported `PositionNormalColorUV32F`/`UInt32` cube payload and exact primitive byte ranges. This is not a second mesh format, renderer fallback, or implicit source-freshness/hot-reload mechanism. On first publication failure it removes only the asset it just registered; replacement failure leaves the previously accepted artifact in place. D3D12 origin raster setup uses the normal Editor registry publication rather than a synthetic unresolvable handle.

### Phase 3E Surface Basis And Frame-Local Material Identity

Assets owns the object-space geometric-normal persistence boundary. A schema-2 artifact accepts only finite unit-length normals within the artifact contract's admitted tolerance, and the public completion helper validates already-authored normals instead of silently regenerating or renormalizing invalid values. A supported glTF triangle primitive either supplies a complete `NORMAL` accessor (`VEC3`, count equal to positions, core `FLOAT`, or `KHR_mesh_quantization` normalized signed `BYTE`/`SHORT`) or supplies none. Quantized normals are admitted only when `KHR_mesh_quantization` appears in both `extensionsUsed` and `extensionsRequired`; unsigned, unnormalized, or optional/undeclared integer normals reject transactionally. Valid imported values are normalized and preserved by direction. Missing normals are derived deterministically from indexed winding with area-weighted accumulation. A degenerate triangle, an unreferenced or cancelling vertex, mixed zero/nonzero artifact normals, malformed accessor/count/type, nonfinite/zero authored value, or non-unit authored artifact value rejects the complete import or migration before registration/artifact replacement; no partial primitive publication is allowed. Mesh artifact schema 3 (2026-12-24) stores `tangent.xyzw`: valid authored glTF tangents are kept, others come from the MikkTSpace reference implementation with its vertex splits, and schema 1 and 2 files gain tangents in memory without being rewritten. Schema 4 adds a material slot to each primitive and is written only when a mesh uses several materials; Scene format 6 does the same for `ExtraMaterialAssets`, while slot 0 stays `MaterialAsset`. One entity per material was rejected because a model would stop being one object. Smoothing policy and non-triangle fallback remain outside this prerequisite.

Renderer acquires one opaque immutable resolver snapshot while preparing one raster frame and retains that exact snapshot in the frame. Row zero is the explicit default/error material. All distinct valid material asset handles referenced by visible mesh instances are sorted by numeric stable handle and copied into rows `1..N`; duplicates reuse the same row. Invalid or missing handles, registered wrong-type handles, and registered Material handles absent from the retained material library map to row zero, whose constants publish `MaterialState = {0, 1, 0, 0}`. Later material-texture and mesh-artifact resolution for that frame must use the retained snapshot, never a fresh read of the globally published catalog. Thus a live Inspector edit, import/reimport, or file-watch event may publish the next catalog after CPU preparation without invalidating or blanking the in-flight frame; the next prepared frame adopts the new generation. These IDs are deterministic only for the prepared frame/catalog generation and must never be persisted or confused with asset handles, Scene entity IDs, or future visibility-buffer IDs.

The shared Scene vertex contract consumes the cooked object-space normal and a row-vector inverse-transpose of the model linear transform, represented by the project convention `S^-1 * R`. This preserves direction under nonuniform scale; a nonfinite or singular transform on any mesh rejects the complete prepared frame rather than publishing partial or corrupt constants. The production D3D12/Vulkan pipeline descriptions use the explicit `sizeof(MeshArtifactVertex)` stride for the schema-2 position/normal/color/UV layout. One shared 384-byte per-instance constant layout carries model-view-projection, normal transform, texture/material state, and appended model-view plus normal-view matrices to both backends; native allocations are 512-byte aligned. Each accepted graph frame retains its exact mesh bundle, material texture resources, and constant allocation until the final accepted graph token is terminal. The Vulkan-only `--scene-surface-basis-material-id-smoke` runs a separate bounded pipeline invocation whose diagnostic pixel entry shares the exact production vertex inputs and constants; normal comprehensive and Editor rendering continue to compile and use `PSMain`. Its independent readback oracle uses an authored oblique `(1,2,3)` normal, nonuniform `(1.3,0.7,2)` scale, and nonzero Z rotation so incorrect inverse/transpose/order fails. This does not establish tangent-space normal mapping, Scene-light evaluation, photometric attenuation, shadows, visibility-buffer identity, D3D12 runtime execution, or MoltenVK execution.

### Phase 3E Fixed Structured SRV And Light-Payload Boundary

The shader-visible light payload was split at the missing RHI authority instead of being implemented as one monolith. The accepted prerequisite admits one optional pixel-stage read-only `StructuredBuffer<uint4>` at `t0,space3`. Reflection, pipeline description, and command binding must agree exactly on that register/space, one resource, the `uint4` element shape, and 16-byte stride. Binding accepts only an exact-device, GPU-only, nonempty buffer with exactly `Structured` plus optional copy usage whose size is divisible by the stride. Every bind attempt and pipeline change clears the active binding, it is required before a draw only when the active pipeline declares it, and native objects used by earlier draws remain retained for the whole recording. D3D12 uses a root SRV without replacing the sampled-table descriptor heaps; Vulkan uses a set-3 NVRHI structured-buffer SRV. The fixed path does not generalize register selection, resource arrays, writable or host-visible binding, descriptor indexing, or arbitrary structured layouts.

Renderer now packs one immutable Scene-light payload as explicit `uint32x4` words rather than a compiler-dependent C++ overlay. The V3 header carries checked section offsets/counts for seven-word light records, the compact directional index list, complete cluster CSR offsets, and local-light indices. Packing validates one selected immutable snapshot view and its matching CPU grid as one identity-preserving publication, including copied and derived type/unit/value/transform data, bounded products and byte size, monotonic CSR offsets, exact final offset, index bounds, directional-only globals, and local-only cluster membership. Failure builds no partial replacement. The exact double-precision photometric value remains recoverable from raw IEEE-754 words; the checked float value and prepared RGB coefficient, reciprocal spot span, and reciprocal range are shader-consumption data rather than persistence authority.

GPU publication uses the existing submitted-frame capacity as its bound. A slot pairs a CPU-write `CopySource` staging buffer with a GPU-only `Structured|CopyDest` buffer and is writable only when no accepted frame retains it. Publication maps/copies/unmaps the staging member, while the same frame graph records the copy, transition, and later raster read without a per-frame synchronous `Device::UploadBuffer` wait. Allocation, mapping, graph-recording, copy, or capacity failure preserves the prior accepted generation/output. A successful publication returns an immutable shared payload retaining both buffers and is retained with the graph until every exact accepted token for that frame is terminal. Production `PSMain` now validates and consumes V3 global/CSR sections for photometric directional, point, and spot evaluation. The separate bounded Vulkan payload diagnostic still proves exact section bytes without conflating that with the independent production-lighting oracle. D3D12 and MoltenVK execution remain separate runtime qualifications.

### Read-Only Texture-Content Initialization Prerequisite

Before a logical sampled-table slot can represent real content, `RHI::Device::UploadTexture` owns one deliberately narrow initialization path. The destination is an exact-device-owned 2D texture with exactly one mip, one array layer, and one sample; it must declare `CopyDest|ShaderResource`, begin in `CopyDest`, and use RGBA8 UNORM or RGBA8 sRGB. The caller supplies engine-owned bytes with the exact format and extent, a row pitch at least `width * 4`, and an exact `rowPitch * height` byte count. No partial boxes, planes, cube faces, compression blocks, or implicit format conversion are admitted.

The D3D12 adapter creates a private upload buffer, copies each source row into the native footprint, records the full-subresource copy and `ShaderResource` transition on Graphics (a D3D12 Copy queue cannot record that shader-read transition), then publishes the wrapper state. Vulkan/NVRHI records its full `writeTexture` on Graphics, then the equivalent NVRHI state transition. Both use the existing `SubmitAndWait` completion-token authority: source bytes and native staging remain alive through submission acceptance and the final wrapper state is published only by the accepted completed submission. This is initialization, not a general asynchronous upload queue, mip generator, resource-residency manager, or descriptor/sampler binding mechanism.

### Exact-Device Immutable Texture Cache

`TextureGpuResourceCache` is the narrow T4B construction and ownership boundary. It receives one validated preferred `TextureArtifact`, an optional separately cooked semantic RGBA fallback, and one exact live `Engine::RHI::Device`. Existing plan selection chooses only a format supported for sampled and copy-destination use by that device. The cache creates the selected full-mip texture, uses the synchronous `Device::UploadTexture` authority, verifies the resulting whole-resource state is `ShaderResource`, and only then publishes a Ref-owned bundle retaining the exact upload plan, payload, resource, selection diagnostic, and monotonic generation.

The key is full value equality over the exact device address, lexically normalized source provenance, asset and texture semantics, complete RHI description, every mip range, and every payload byte; no hash collision can alias a generation. A hit returns the same bundle. Changed content creates a new generation. Capacity uses deterministic least-recent eviction with the generation as tie-break, but eviction and `Clear` drop only cache ownership, so accepted frames can retain an external bundle. Selection, creation, upload, or final-state failure does not mutate accepted entries or the caller's prior output. Device addresses are only live-instance identities: callers must clear the cache and release all external bundles before device destruction or address reuse. This boundary allocates no sampled-table slot, infers no filename semantics, changes no material, and provides no streaming or residency policy; T4C owns stable-handle table publication and exact GPU-retired replacement/removal.

### Stable Texture-Table Publication And Retirement

`TextureTablePublication` is the sole T4C mutation coordinator over one owned `RHI::TextureBindingTable`. A stable `(texture asset, sampler)` view can allocate a real handle only from a nonzero-generation T4B bundle whose asset, immutable upload plan, exact-device texture description/ownership, and published `ShaderResource` state agree. Multiple sampler views may retain the same immutable GPU resource, but each has a distinct generation-safe handle. Any invalid, foreign, incomplete, mismatched, duplicate-changing, or capacity-exhausted request returns the table's retained error handle without altering accepted views or slots. Sampler meaning is supplied explicitly by the caller; this layer never derives it from a filename or role.

After a submission is accepted, the caller records the exact completion token and every bound handle in submission-acceptance order. The coordinator retains those bundles within the same four-frame bound as the current submitted-frame owner and records the latest accepted use per asset/sampler view. Queueing replacement or removal freezes only that stable view to the error handle for new recordings, while `TextureBindingTable` deliberately keeps its old published slot visible to already accepted native work. The view owns its sampler for its lifetime; content replacement cannot mutate it into another view. The pending record retains the old bundle, replacement bundle when present, operation kind, and exact latest-use token. Earlier, foreign, untracked, and incomplete tokens cannot publish the operation. Exact `Complete` or `Failed` retirement releases the matching accepted-frame references and either exposes the replacement through the same handle or removes the slot and advances its generation before reuse. Sibling views retire independently, including when their operations share one terminal token. Calls must be serialized in actual submission-acceptance order. Device-idle shutdown releases frames, operations, views, and the owned table before device destruction. Native binding remains the already accepted bounded-table implementation; T4 parent integration owns catalog resolution, cache acquisition, and real Scene workflow use.

`TextureRuntimePublication` is the accepted T4 composition authority. Its convenience entry point acquires the atomically published resolver snapshot and monotonic generation together, while Scene rendering supplies the exact snapshot already retained by raster preparation. Material lookup, selected target plus optional matching fallback, texture cache acquisition, and T4C mapping all remain within that one generation; a resolution sequence must never reload global publication state between those steps. Its logical key is `(texture asset, sampler)`: compatible views share the cache bundle/resource but not the table handle or lifetime state. Each accepted frame supplies the exact handles actually recorded and its exact submission token; error and duplicate handles add no lifetime reference. A later catalog generation queues one replacement/removal for each resolved view against that view's latest accepted use and returns the declared error handle to new recordings while the operation is pending. Scalar material-only edits whose texture bundles are unchanged advance the entry's catalog generation while preserving the same handles. If the latest accepted use was already retired normally, the coordinator remembers its terminal state and commits a newly discovered content operation immediately against the same token. If the handle never appeared in accepted GPU work, the publication layer may synchronously replace or remove it through the narrowly named unsubmitted table operations; it must not fabricate a token or retain a dead slot until shutdown. Resolution, artifact validation, target selection, upload, table allocation, stale-handle, and pending-operation failure all preserve the error-resource rule.

The D3D12 and Vulkan Scene viewport renderers create the coordinator only after their device and pipeline are valid and release it only after device idle, before device destruction. The T4 native smoke composes catalog storage, preferred upload, table publication, simultaneous `LinearWrap` and `PointClamp` views over one resource, accepted submissions, exact-token replacement/removal of both views, failure-to-error behavior, and idle release on the selected backend. This lifecycle integration deliberately does not bind a Scene material yet: T5 owns material texture/sampler semantics, render-snapshot consumption, and the exact point where accepted draw handles are handed back to this coordinator.

T5A extends the same immutable publication state with a copied `MaterialLibrary`; registry, mesh/texture resolvers, and material values now advance under one monotonic generation. Material lookup first requires that generation's registry to classify the stable handle as `Material`, then requires a value in that generation's library, and copies the result only after both checks succeed. Editor startup/default creation, project load, history restoration, imports that mutate the registry, explicit material save/smoke, and live Inspector edits all publish the registry and material library together. Mutable authoring changes after publication cannot alter an acquired snapshot. This prerequisite does not yet declare sampler state, validate texture roles against material slots, resolve a texture, bind the sampled table, or change shader output.

T5S gives the authoring asset an explicit backend-neutral sampling declaration before T5 consumes it. Every BaseColor, Normal, ORM, Emissive, Opacity, and CallistoControl slot independently selects `LinearWrap`, `LinearClamp`, `PointWrap`, or `PointClamp`; schema 2 requires exactly one declaration per slot and rejects missing, duplicate, unknown-slot, or unknown-mode data transactionally. Schema 1 has no sampler records and therefore migrates all six slots to `LinearWrap`, matching the native table's former effective default. The Material Inspector edits and republishes those declarations through the accepted T5A catalog boundary. Assets owns only persisted sampling intent: T5 remains responsible for mapping it to the existing RHI sampler enum, validating texture role/color-space compatibility, resolving table handles, and proving shader-visible Scene consumption. Anisotropy and broader sampler LOD policy remain Phase 4 work.

T5B accepts the first textured Scene draw on native Linux Vulkan without overstating the full T5 gate. The default prototype material references a deterministic seven-level sRGB base-color artifact produced through the ordinary normalized RGBA cooking path. Scene rendering resolves material and texture content from one immutable catalog generation, validates slot semantics, maps the declared sampler, binds the shared sampled table, and retains the exact texture bundle through the raster completion token. The shared shader has semantic defaults for all six absent slots and samples the declared base/normal/ORM/emissive/opacity/control handles when present; its normal texture was not yet used for lighting; tangent-space normal mapping replaced that on 2026-12-24. Vulkan's unchanged table realization and mapped constant-buffer frame ring are cached under the existing GPU-retirement bounds. The table capacity is selected once from the exact adapter's sampled-image/sampler limits and then shared by shader compilation, reflection, logical publication, native realization, and cache construction; the local RTX device retains 4096 while smaller portability devices use their truthful limit. D3D12 contains the mirrored consumer but remains unqualified in this Linux slice, and full T5 still requires exact native readback for auxiliary semantics and mip choice.

T5C makes that remaining shader evidence exact without creating a second material implementation. `EditorViewport.hlsl` retains its production entry and adds a narrowly test-only probe entry compiled with a bounded table capacity; both use the same constants, texture indices, declaration/error masks, register spaces, and sampler table. Three immutable material sets rendered in one real RHI submission expose eight exact cells: BaseColor mip 0 and mip 1, Normal, ORM, Emissive, Opacity, CallistoControl, and error state. Deliberate byte patterns distinguish sRGB decode from linear sampling, declared point/linear and clamp/wrap behavior, semantic defaults, and error-resource routing. The runtime retains the resolved handles under the accepted submission and retires only its exact completion token. This oracle is implemented once through the backend-neutral RHI and passes on Linux Vulkan; D3D12 qualification remains the Windows harness gate.

### D3D12 Viewport Pipeline Reload Contract

The current D3D12 viewport renderer watches its selected Slang source and submits DXIL/SPIR-V package work through the shared asynchronous shader service. Each observed source revision receives a monotonic ticket in the current renderer/device epoch. A newer ticket supersedes older work; shutdown or device replacement invalidates every outstanding ticket. Only the current, previously unpublished ticket may publish.

Publication is failure-atomic at the renderer boundary: both portable packages, both D3D12 shader objects, and the complete graphics PSO must be valid before the active shader/pipeline references change. Compilation or PSO creation failure leaves the last valid generation active. The render graph captures the active PSO when recording a frame, and its submitted-frame owner retains that exact reference until the accepted GPU work retires, so live replacement cannot destroy an in-flight generation.

This is the smallest current consumer-specific mechanism. The source-path override and bounded smoke mode exist only to exercise a disposable copy without mutating the checked-in shader. They are not a public asset workflow, a generic file-watcher or hot-reload framework, or evidence for Vulkan and other backends; those boundaries require real consumers and backend-specific verification before extraction.

## Advanced Backend Features

The RHI facade must reserve extension points for features that are too new or too vendor/platform-specific to be baseline:

| Feature | Policy |
| --- | --- |
| DirectX Work Graphs / mesh nodes | Future GPU-driven backend for cluster culling, material queues, ray queues, and procedural work expansion. Not required for v0. |
| Vulkan device-generated commands / shader enqueue | Vulkan-side equivalent family for GPU-generated work. Keep as future backend path. |
| Shader Execution Reordering | Optional ray tracing acceleration path. Baseline ray shaders must still run without it. |
| Cooperative Vector / neural shader support | Optional neural rendering acceleration. Do not require it for core materials or lighting. |
| AMD DGF/DGFS | Optional geometry cook/runtime representation. RHI exposes buffers/metadata; content can decode to ordinary meshlets. |
| RTX Mega Geometry / CLAS | Optional high-end RT geometry backend. It may accelerate dense cluster AS builds but cannot be the only representation. |
| DLSS/XeSS/FSR/NRD/RTXDI/AMD Ray Regeneration/Radiance Caching | Optional integration modules after the native path passes quality/performance gates. |

All such integrations must report capability, cost, memory, debug source, and fallback path in the profiler.

## Daylight Cycle Support

Decision:

```text
The engine supports daylight cycles as a first-class feature.
```

A project can choose:

1. **Art-directed sun path**: default for games.
2. **Real geospatial sun path**: latitude, longitude, date, time zone, and time scale.
3. **Hybrid**: real sun path with art-directable offsets, compression of dawn/dusk, or cinematic season/time controls.

For real sun position, use a Solar Position Algorithm path. NREL SPA reports very high angular accuracy and is suitable for simulation/AEC/geospatial modes. Games should still expose an art-directed mode because real noon, sunrise, and seasonal paths are often not the most playable or dramatic.

## Sky And Atmosphere

Baseline:

- Physically based sun/sky model.
- HDR sun and sky radiance.
- Aerial perspective/fog.
- Dynamic exposure pipeline. The current executable prerequisite is the renderer-owned project exposure control: either manual `EV100` or calibrated camera-style aperture/shutter/ISO resolving as `EV100 = log2((N * N) / t * (100 / ISO))`, then `scale=exp2(-effectiveEV100)`. It remains project-owned rather than Scene camera-owned until a per-camera lighting-validation consumer requires that authority; automatic metering is built (contract Section 17), exposure zones remain future work.
- Display-referred grading occurs only after the scene-referred HDR lighting result has passed through the accepted neutral tone mapper. The current executable controls are analytic post-tone-map saturation and midpoint contrast with identity defaults; they are not light-unit calibration, exposure compensation, or a texture-backed LUT path.
- Weather/cloudiness as an art-directed modifier.

Implementation path:

1. Start with Hosek-Wilkie or Preetham-style analytic sky for fast iteration.
2. Move to Bruneton/Hillaire-style precomputed atmosphere for production outdoor rendering.
3. Add volumetric clouds/weather after the sun/sky and lighting cache are stable.

The sun/sky system must output:

- Sun direction.
- Sun angular radius.
- Sun color/radiance.
- Sky irradiance SH/SG.
- Sky reflection cubemap or procedural sky sampling.
- Atmosphere/aerial perspective parameters.

## Baked Lighting For Daylight Cycles

The right model is not "fully baked day/night."

Decision:

```text
Current-frame dynamic direct lighting + time-keyed probe/lightmap indirect/static lighting.
```

Direct lighting:

- Sun/moon direction updates continuously.
- Direct sun/moon shadows are current-frame shadow maps plus optional ray residual correction.
- Hero contact shadows and high-frequency occlusion are current-frame.
- Do not bake moving sun direct shadows as the baseline; blending direct-shadow lightmaps creates double-shadow and ghosting problems.

Baked/static lighting:

- Static indirect bounce from sun/sky can be precomputed.
- Static skylight occlusion can be precomputed.
- Interior bounce, color bleeding, and ambient visibility can be precomputed.
- Dynamic objects sample probe volumes/light fields.

Runtime data:

| Data | Purpose |
| --- | --- |
| Directional lightmaps | Static surfaces with normal-map-aware indirect response. |
| Adaptive irradiance/light-field probe volume | Unified indirect GI for dynamic objects, static LODs, volumetrics, and zone transitions. |
| Reflection probes/cubemaps | Time-keyed rough/specular environment lighting. |
| Sky SH/SG | Cheap global diffuse/ambient term. |
| Occlusion/visibility terms | Stable contact/interior darkness and sky visibility. |

Static and dynamic objects must consume the same indirect-lighting API so dynamic characters do not pop out of baked environments.

## Adaptive Lighting Keyframes

The user idea of "10 lightmaps over the day" is good, but the spacing should not be equal in time.

Decision:

```text
Bake time-of-day keyframes adaptively by maximum interpolation error in lighting space.
```

Why:

- Noon changes slowly.
- Sunrise/sunset changes quickly.
- Shadows rotate faster at some times than others.
- Interior lighting may change suddenly when sun reaches a window.
- Weather/sky color may change perceptually even if the sun angle changes little.

Authoring controls:

```text
Min keyframes: 3
Max keyframes: user/project budget, often 6-16
Error threshold: low/medium/high or numeric
Priority masks: exterior, interior, hero route, gameplay space
Memory budget: MB
Bake quality: preview/final
```

Bake algorithm:

1. Generate a dense candidate timeline, for example every 5 to 15 minutes of game time.
2. For each candidate, compute sun/sky state:
   - Sun direction/color/intensity.
   - Sky irradiance.
   - Shadow direction.
   - Weather/cloud modifier.
3. Start with required anchors:
   - Night.
   - Dawn.
   - Noon.
   - Sunset.
   - Any user-pinned dramatic/gameplay time.
4. Bake or cheaply estimate lighting at anchors and candidates.
5. Interpolate between current keyframes.
6. Measure error against candidate reference data.
7. Insert the candidate with highest weighted error.
8. Repeat until error is below threshold or memory/keyframe budget is reached.

Error metric should include:

- Lightmap irradiance delta.
- Probe SH/SG coefficient delta.
- Directional irradiance lobe direction change.
- Shadow/occlusion change in marked gameplay areas.
- Perceptual luminance/color difference.
- Artist-painted importance masks.

This is better than using the sun-speed derivative alone. The derivative is useful as a heuristic for candidate placement, but final keyframe placement should minimize visible lighting error.

## Runtime Blending

Runtime chooses the two nearest keyframes or a small interpolation neighborhood:

```text
key A + key B + blend factor
```

Rules:

- Blend indirect lightmaps/probes/reflection captures in linear HDR.
- Keep direct sun/moon lighting live and current-frame.
- Use hysteresis only for resource residency, not for visible color accumulation.
- Preload upcoming keyframes before time reaches them.
- If a keyframe is missing, fall back to coarser resident lighting data, never block rendering.

Optional quality modes:

- **Low**: 2-4 lighting keys, direct sun current-frame, probe-only indirect.
- **Medium**: 6-10 adaptive keys, directional lightmaps + probes.
- **High**: 10-16 adaptive keys, directional lightmaps, probe volumes, reflection keys, ray residuals.
- **Cinematic/static**: direct lighting may be baked into keyframes for fixed scenes.

## Water Lighting Integration

Water is a consumer of the same scene-referred linear-HDR sun, sky, atmosphere, probes, reflection routing, froxel/volumetric lighting, shadowing, and exposure contracts. It must not introduce a water-only light or exposure authority. Its baseline combines dielectric Fresnel with complementary transmission, depth-valid refraction of a defined pre-water opaque scene, RGB absorption over traveled water distance, bounded in-scattering, and exposure-aware non-emissive foam/spray.

Sky and reflection probes are the portable reflection fallback; current-frame SSR, bounded per-body planar reflection, and sparse Phase 9 ray miss fill are independently capability- and budget-gated. Underwater rendering reuses the volumetric-lighting contract and handles the air/water boundary, Snell window/total internal reflection, and waterline stability without double-applying fog. Caustics, temporal histories, anisotropic glitter, and spectral/local-zone-derived optics are optional paths with explicit non-temporal fallbacks and separate cost reporting. The complete simulation, query, optical, and physics contract is [WATER_ARCHITECTURE_AND_RESEARCH.md](WATER_ARCHITECTURE_AND_RESEARCH.md).

## Compression

Naively storing 10 full HDR lightmap sets can be expensive.

Baseline:

- Use virtualized lightmaps.
- Stream only needed regions/mips.
- Store lightmaps in HDR-capable compressed formats where supported.
- Store probes as quantized SH/SG coefficients.

Next step:

- Delta-compress lighting keys against a neutral/base bake.
- PCA or basis-compress temporal lightmap variation.
- Separate time-invariant occlusion from time-varying irradiance.
- Use lower resolution for slowly varying indirect terms.

Important rule:

```text
Do not solve memory by reducing lighting key count until transitions visibly pop.
Use adaptive keys plus compression.
```

## Editor Workflow

Guided workflow:

```text
choose world scale -> choose sun mode -> choose time range -> choose bake budget -> preview key placement -> bake -> inspect error heatmap -> accept or refine
```

The editor should show:

- Sun path curve.
- Keyframe positions on the day timeline.
- Memory cost estimate.
- Bake time estimate.
- Error heatmap.
- Areas where interpolation fails.
- Probe/lightmap residency.
- Runtime cost per platform target.

Automation:

- For beginner projects, choose sane default keys automatically.
- For realistic projects, ask for location/date/time.
- For stylized projects, expose dawn/noon/sunset color and contrast sliders.
- For performance targets, reduce lightmap/probe resolution first, then reduce key count.

## First Implementation Order

1. Add NVRHI backend behind `Engine::RHI`.
2. Add render graph/resource validation above NVRHI.
3. Add presentation pacing and instrumentation at the native swapchain boundary.
4. Add dynamic directional sun/moon light with art-directed path.
5. Add analytic sky model and sky SH output.
6. Add static lightmap/probe data format.
7. Add single-time bake import/runtime sampling.
8. Add time-keyed probe blending.
9. Add time-keyed directional lightmap blending.
10. Add adaptive keyframe selection/error heatmap.
11. Add geospatial SPA sun mode.
12. Add compression/PCA/delta storage for lighting keys.
13. Add production atmosphere and weather.

## Presentation Timing And Latency Policy

Presentation belongs to the platform swapchain layer, outside NVRHI. The engine must treat simulation cadence, CPU `Present` cadence, GPU completion, and display cadence as separate signals. No single overlay metric is sufficient evidence of smoothness or input latency.

### User And Project Policy

`Smooth Frametime` is an opt-in frame-pacing setting, not the engine default and not a synonym for VSync, VRR, low-latency queue control, or fixed-step simulation.

- The engine default is `Responsive`. It adds no engine-side cadence-smoothing cap or delay and does not deliberately discard an already-produced render result to manufacture a smoother metric. This is the competitive/esports-safe baseline; a project or player may still choose an explicit high cap, synchronization mode, or tearing policy.
- `Smooth Frametime` may target the display cadence or a project-defined rate/range and may deliberately reduce peak render throughput to improve cadence. It paces at frame start before input sampling and simulation, never by sleeping after rendering or immediately before `Present`. Missing a target is reported; the engine should not render work merely to throw it away.
- Project Settings store the serializable default. A developer can expose the same contract in shipped game settings, where the runtime/player value overrides the platform/project default, which overrides engine-default `Responsive`.
- Presentation sync/VRR/tearing, frame-delivery mode (preserve FIFO versus an explicitly selected latest-ready/replacement policy), maximum frames in flight, portable or vendor latency mode, and fixed simulation cadence remain independent settings. Any mode allowed to replace or drop a queued presentation must say so explicitly.
- Disabling `Smooth Frametime` does not disable swapchain acquire, per-image fence, resource-lifetime, or queue-completion waits required for correctness. Those waits are not smoothing.

### Smooth Frametime Mechanism And Research Provenance

The design input was a user-supplied Gemini discussion containing a community explanation of RTSS `ASYNC`, Front Edge Sync (FES), a maintainable frame cap, VRR, VSync, driver low-latency modes, and NVIDIA Reflex. The named modes and their timing points are preserved here because collapsing them into generic “frame pacing” loses the proposed mechanism. The explanation is research input, not proof of RTSS internals; implementation must use engine-owned clocks, markers, source inspection where available, and display/latency measurements.

The accepted product shape is:

- `Responsive` remains the default competitive profile. It adds no artificial cadence wait. Portable low-queue-depth control and optional Reflex/Anti-Lag-class integrations are measured independently.
- `Smooth Frametime` is an optional engine-owned analogue of the reported RTSS `ASYNC` goal: trade some peak throughput and latency for evenly spaced CPU-frame starts and GPU work delivery under a maintainable cap.
- A smoothness-oriented test profile combines the ASYNC-style pacer with GPU headroom, VRR, and an explicitly selected VSync/boundary policy. A cap several FPS below the VRR ceiling is a starting test condition, not a universal constant or hidden default.

The primary engine candidate is an **inter-frame boundary wait**:

1. Complete and submit the current frame, call `Present`, and record the actual timing markers.
2. Compute the next target CPU-frame start from a monotonic phase accumulator; do not derive it by repeatedly adding sleep duration to “now.”
3. After the prior frame's submission/`Present` path and before polling/sampling input or simulating the next frame, use a coarse sleep plus an optional short measured high-resolution wait to reach the target boundary.
4. Start the next frame from fresh input, simulate, render, submit, and present normally. If late, begin immediately and advance/reset the phase without catch-up bursts or sacrificial rendered frames.

The supplied explanation also describes RTSS `ASYNC` as holding CPU-produced work and releasing it to the GPU at the target boundary. Because that is a different control point from an after-`Present` inter-frame wait, preserve it as a separately instrumented **submission-gate candidate** rather than silently claiming the two are identical. Compare both placements for CPU/GPU overlap, queue depth, cadence, displayed smoothness, and input latency before accepting one.

FES is a third and distinct candidate: it delays immediately before the current `Present` to target the display's front edge. The supplied research warns that this placement can make telemetry sampled near `Present` look flat without eliminating visible engine stutter. It is not the normal `Smooth Frametime` path; retain it only as a measured experiment, especially for frame-generation timing, and require display-stage evidence rather than a flat application frametime graph.

“Frames lost to a cap” means intentionally not starting extra work above the selected cadence, not rendering completed frames and throwing them away. Rendered, submitted, presented, replaced, and displayed frames remain separately counted.

### In-Game Frametime Capture Contract

The in-game profiler owns its timestamps. It must not derive “frametime” solely from calls observed at the limiter or `Present` hook, as an Afterburner/RTSS-style overlay can sample beside the injected delay and display an artificially flat graph. One monotonic frame ID must follow the same work through all available stages.

The default profiler view reports separate series rather than one ambiguous number:

- **Game-frame interval:** `FrameStart[N] - FrameStart[N-1]`, captured at the engine's authoritative start boundary. This includes the inter-frame pacing wait and exposes the cadence actually delivered to input/simulation.
- **CPU active work:** from input/simulation start through render-submission completion, excluding the intentional pacer wait.
- **Intentional pacing wait:** requested target, actual wake/release time, sleep/spin duration, and overshoot. It must remain visible rather than being absorbed into a misleadingly short CPU-work value.
- **Present call cost and present cadence:** `Present` begin-to-end duration and the interval between matching present markers, reported separately.
- **GPU work and completion:** per-frame calibrated GPU begin/end/completion where supported, correlated to the same frame ID.
- **Display cadence:** actual displayed-time intervals from platform feedback or PresentMon-equivalent evidence. If unavailable, show `unavailable`; never rename present cadence as display cadence.
- **Input latency markers:** input sample to simulation, submit, present, and display where measurable. Do not infer click-to-photon latency from CPU timestamps alone.

The input sample is the completion of the engine-owned platform event poll for exact application frame `N`, after the timing frame and mandatory pre-frame backend wait are established but before immutable frame-input publication and `InputSimulation`. It is not the task that copies timestep data, a callback from the preceding frame's tail, or a GPU/presentation marker. The sample record must carry exact frame identity and a monotonic timestamp; QPC is additional attachment/correlation evidence when active, not a requirement for normal traces. Duplicate, late, wrong-frame, or missing samples are unavailable rather than borrowed. This boundary must be implemented and verified before input-to-stage intervals are published.

The implemented boundary uses `PollEvents` once per active frame and records `InputSample` before simulation; minimized polling has no renderer sample. Its pure validator is failure-atomic, and native D3D12/Vulkan traces retain mandatory waits separately. This enables the following same-frame interval work but does not itself make `InputLatencyAvailable` true.

Same-frame engine-stage latency publication is now implemented: input-to-simulation, input-to-native-submit, and input-to-`PresentEnd` share the sample's exact application frame and must be finite, nonnegative, and ordered. Missing or contradictory endpoints publish nothing. These fields are diagnostic CPU/presentation intervals, not input-to-GPU-completion, input-to-display, or click-to-photon measurements; `InputLatencyAvailable` remains false until an admitted end-to-end source exists.

Source-alignment invariant: cadence interval `FrameStart[N] - FrameStart[N-1]` terminates on timing record `N`. The InterFrame release for `N` is inside that interval, while SubmissionGate wait, CPU/GPU work, and `Present` that can delay the next start originate on `N-1`. Diagnostics must retain those source frame IDs and their frozen policies rather than comparing cadence `N` with current work `N`. Delayed exact GPU publication for `N-1` may amend only its associated retained cadence `N`. Backend presentation evidence must be an immutable frame-keyed publication; copying the latest mutable backend state is not sufficient. Missing, gapped, evicted, contradictory, or non-exact evidence remains `unavailable`/`Unresolved`, and no engine or present interval becomes display cadence.

Current implementation (2026-07-18): renderer timing records retain the consecutive cadence predecessor and the exact effective-limiter source frame. The pure classifier evaluates InterFrame on `N`, all prior-work candidates on `N-1`, requires the candidate's own valid Smooth policy, and rejects multiple qualifying candidates rather than imposing an unsupported priority. D3D12/Vulkan present attempts publish an exact application frame ID; delayed GPU `N-1` can amend only retained `N`, including benchmark schema 4. Deterministic tests cover first/gapped state, current-work non-borrowing, both pacing candidates, conflicting evidence, mismatched present identity, low-rate scheduling tolerance, and delayed GPU reclassification. Local native D3D12 and Vulkan target-change smokes enforce the same source-frame relationship. This qualifies engine/present-source diagnosis only, not monitor cadence or input latency.

The graph must retain spikes and missed deadlines. Aggregation may add p50/p95/p99 and 1%/0.1% lows, but it must not average away individual long frames or rescale each mode so that different pacing policies appear equally stable. External overlay data remains a comparison condition, not the in-game source of truth.

### Backend Mechanisms

Windows D3D12:

- Use a flip-model swapchain with `DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT` when the window/presentation mode supports it.
- Wait on the frame-latency object before input sampling, simulation, and rendering, then present the freshly rendered result immediately. Do not make a generic sleep immediately before `Present` the engine pacing policy.
- Expose queue depth as a profiled policy input. Maximum frame latency one is the initial low-latency candidate; allow two when measurements show that added CPU/GPU overlap is needed. Queue depth is not `Smooth Frametime` and must not be changed implicitly by that toggle.

Vulkan:

- Keep FIFO presentation and engine-side timing as the portable preserve-order fallback. Latest-ready/mailbox replacement and immediate/tearing behavior are separately named frame-delivery policies, never hidden smoothing behavior.
- When the selected device and surface expose `VK_EXT_present_timing`, opt in behind a capability check, collect presentation feedback, and use its timing controls only through the swapchain policy. Never make this extension mandatory for portability.
- Do not design around the older `VK_GOOGLE_display_timing` path; it remains a possible compatibility experiment, not the preferred cross-vendor contract.

Current implementation audit (2026-07-13): no current backend contains an explicit engine frame-skip/discard policy. D3D12 nevertheless hard-codes the waitable swapchain, maximum latency one, and synchronized `Present(1, 0)`; Vulkan hard-codes FIFO; the dormant OpenGL path requests swap interval one. The project/runtime settings contract above is absent, so these are bootstrap implementation choices rather than a completed default-policy implementation. The corresponding `PLAN.md` items remain unchecked.

VRR and vendor latency technologies are profile inputs, not correctness mechanisms. Respect the user's VRR and driver settings, but do not claim that VRR repairs missed frame budgets. NVIDIA Reflex may become an optional Windows/NVIDIA latency integration after the portable pacing and instrumentation path exists; it is not a substitute for that path.

RTSS `ASYNC`, RTSS FES, MSI Afterburner, and Special K may be useful external reference conditions. The engine must not require them or claim undocumented implementation equivalence. An automated RTSS condition requires a supported, versioned, exact-process/profile control interface plus captured before state, verified applied state, bounded failure cleanup, exact restoration, and a receipt; installation alone is not such an interface. If no supported non-UI transactional path exists, keep the candidate unavailable to automation and use an explicit bounded manual evidence gate rather than guessing persistent config formats or driving the UI. Claims such as a fixed one-frame cost, display-level timing, or frame-generation benefit require measurements on the target hardware and presentation path before they affect an engine default.

### RTSS `ASYNC` Protocol Audit And Manual Gate (2026-07-18)

Read-only audit evidence identifies installed `RTSS.exe` as 7.3.5.28001, with valid Authenticode signer Alexey Nicolaychuk and SHA-256 `786D9C786C085D4BF14C6E2F08AB1779E01741CEEEB367F8C11DB4AB99F9F68D`; no RTSS process was running during the audit. The bundled official SDK profile interface exports `Enum`, `Load`, `Get`, `Set`, `Save`, and `Update`. Its documented properties include `FramerateLimit`, but no ASYNC/limiter-mode selector. Bundled ReadMe page 6 distinguishes the default async limiter, FES/back-edge, and Reflex, and says Reflex falls back to the default async limiter, but supplies no profile-property encoding for that choice. `Save`/`Update` are not documented as an atomic transaction or crash-recovery protocol, and `UpdateProfiles` reloads all running 3D applications. RTSS shared memory is telemetry, not a control surface.

Accordingly, exact-Editor `ASYNC` is unavailable to automation for this installed/versioned interface. No configuration-file format may be inferred, and UI automation is prohibited. The accepted manual evidence gate is deliberately bounded: an operator records the exact `Editor.exe` path/profile and RTSS version/hash; captures before state for limiter mode, target, FES/scanline/frame-generation, and global/profile scope; changes only that exact Editor profile in the RTSS UI to the requested async condition; captures after state; runs one bounded benchmark; restores every exact prior value immediately, including after failure or timeout; captures restored state; and signs a receipt. The gate must not mutate a global profile, another profile/process, driver state, FES, or frame-generation state implicitly. It establishes a safe reference-condition protocol only; it neither proves that RTSS ASYNC executed nor supplies a production Smooth winner.

### Production Smooth Evidence Dependency Order (2026-07-18)

The production comparison is intentionally split into independently reviewable evidence prerequisites before the default-selection decision. First, the automated native bundle runs the existing schema-5 60/120 FPS engine matrices for D3D12 and Vulkan, attaches PresentMon to the exact D3D12 editor PID, and records a fail-closed Vulkan attachment attempt. It preserves immutable raw streams, joined reports, and condition manifests. It is provisional engine/present-source evidence: it does not establish physical display cadence, monitor/VRR state, input or photon latency, RTSS execution/configuration, or a winner.

Second, each admitted external reference condition uses the bounded exact-Editor RTSS manual gate and produces signed before/apply/bounded-run/restore evidence. FES and frame generation remain distinct mechanisms: they enter only when explicitly named as separate conditions with separately captured state and evidence, never through an implicit profile, driver, or application mutation.

Third, selection criteria that rely on input latency, physical display cadence, or VRR require an admitted source and control path for those signals before they are used. Same-frame engine input-to-`PresentEnd` remains a diagnostic CPU/presentation interval, not photon latency. An unavailable admitted source remains unavailable for that condition; engine or present cadence cannot be substituted. Only after these prerequisites may the parent comparison reconcile candidate conditions and select or reject a production default.

The first production bundle exposed a deadline-primitive prerequisite rather than a candidate winner. On the local Windows D3D12 path, waited releases overshot their requested deadlines by roughly 14.3 ms p50 and 15.5 ms p99, so the existing `steady_clock` plus `std::this_thread::sleep_until` implementation cannot qualify 60/120 FPS behavior. The magnitude and source code make Windows timer/scheduler oversleep the strongest inference, but the project does not call it the sole cause until the replacement A/B evidence isolates it. Platform therefore owns the system deadline primitive while Renderer retains target policy, InterFrame/SubmissionGate control points, phase anchoring, source alignment, and no-drop behavior. Windows first requests one unnamed, non-inheritable `CREATE_WAITABLE_TIMER_HIGH_RESOLUTION` timer per pacing clock, waits only until an at-most-0.5 ms final-tail boundary, and reports timer wait, active tail, actual release, overshoot, and fallback reason. The final active tail is bounded so the engine never busy-spins an interval. Creation, arm, or wait failure degrades to the existing portable steady-clock wait and remains visible; it cannot silently move the wait before `Present`, alter mandatory waits, or discard/replace a frame. Global `timeBeginPeriod` is rejected because it changes process/system timer policy and has documented scheduler/power and Windows 11 occlusion qualifications. Microsoft documents the high-resolution waitable-timer flag for Windows 10 version 1803 and later and the required handle lifetime: [CreateWaitableTimerExW](https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-createwaitabletimerexw), [SetWaitableTimerEx](https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-setwaitabletimerex), and [timeBeginPeriod](https://learn.microsoft.com/en-us/windows/win32/api/timeapi/nf-timeapi-timebeginperiod).

Implementation acceptance on 2026-07-18 isolated the deadline primitive as a real dominant contributor at 60 FPS. The Platform waiter owns a least-privilege timer handle and a narrow deterministic platform seam; schema 6 records the selected primitive, fallback/reason, timer and portable wait durations, final-tail budget/actual, process-CPU/wall proxy, requested deadline, release, and overshoot per applied intentional wait. The complete D3D12/Vulkan 60/120 matrices reported the Windows high-resolution timer with no fallback and a tail budget no greater than 0.5 ms. D3D12 release overshoot became roughly 0.0010-0.0014 ms p50 and 0.0195-0.3891 ms p99 across the four waited conditions instead of the pre-fix roughly 14-15 ms. This A/B result supports the timer/scheduler diagnosis for the prior 60 FPS doubling. It does not claim that the timer is the only cause of cadence misses: at 120 FPS measured CPU/render/present work frequently already exceeds the 8.33 ms target, and Vulkan presentation stalls remain separately visible.

## Open Questions

- Whether first bake implementation should be internal GPU baker or imported from external tools.
- Whether probe volume should be sparse brick/octree, cascaded grid, or artist-placed probes for v0.
- Whether high-end static GI should use light field probes, DDGI-like probes, or directional lightmaps first.
- How much direct baked lighting to support for mobile/static scenes.

## Phase 3 Basic PBR Material-ID Baseline

The first production Scene PBR consumer is deliberately per draw. Renderer raster preparation resolves immutable material assets into deterministic frame-local rows, and the per-instance constant payload carries the selected row number plus explicit row-zero error state. The shader does not introduce a persistent shader ID or a structured material table. Row zero is visible bright-magenta scene-linear error output rather than a plausible default surface.

The accepted analytical-light equations are GGX distribution, height-correlated Smith GGX visibility, Schlick Fresnel with dielectric `F0=0.04`, and Disney/Burley diffuse without an additional Fresnel multiplier. Material base color times the decoded base-color texture defines `surfaceBaseColor`; constant publication rejects a component outside `[0,1]`, and vertex color does not retint the baseline. Perceptual roughness is floored at `0.045`, mapped to `alpha=p^2`, and that alpha is used in Burley `Fd90`. The output remains nonnegative unclamped scene-linear HDR until the existing exposure, Khronos PBR Neutral tone-map, grading, and sRGB handoff. Direct-light evaluation does not consume ORM occlusion; that channel is reserved for an indirect-light consumer.

The original material-ID closure used one renderer-owned neutral preview so its BRDF oracle did not depend on a then-future light payload. That preview is now retired from production Scene permutations: V3 Scene-light records drive the same GGX/height-correlated-Smith/Schlick/Burley path. Directional lux is consumed directly after Rec.709 luminance normalization; point lumens are normalized over `4*pi`; spot lumens are normalized by the exact integral of a squared cosine ramp; and locals use inverse-square falloff with a smooth finite-range window. The old preview remains only in shader-tool permutations compiled without a Scene payload. Tangent-space normal mapping, Callisto/Proxima controls, two-sided shading policy, shadows, indirect lighting, D3D12 execution, and MoltenVK execution remain later or separately gated mechanisms.

## Phase 3 Debug Visualization Baseline

The first renderer-owned debug surface has four frame-coherent modes: normal Lit output, stable persistent-material identity color, transformed geometric normal, and primary-shadow caster classification. The material color derives from the persistent asset handle rather than the sorted frame-local row; row zero remains the existing error state. Mode, selected entity, and bounds visibility are captured with the immutable prepared Scene frame, so a live toggle cannot reinterpret work already being recorded.

Selected entity bounds are a post-tone-map overlay generated from the resolved mesh AABB and prepared model-view-projection. Homogeneous frustum clipping precedes division, and a missing/hidden selection emits no segment. The overlay uses a distinct RGBA8 intermediate and is a conditional eighth RenderGraph pass; ordinary frames remain the established seven-pass graph. A camera with zero visible meshes remains a valid sky frame. These debug modes expose current raster/material/shadow state only; they are not visibility-buffer IDs, picking, general gizmos, physics/navmesh visualization, overdraw, or capture-tool qualification.

## Sources

- NVRHI GitHub: https://github.com/NVIDIA-RTX/NVRHI
- NVRHI Programming Guide: https://github.com/NVIDIA-RTX/NVRHI/blob/main/doc/ProgrammingGuide.md
- NRI GitHub: https://github.com/NVIDIA-RTX/NRI
- NRI Samples: https://github.com/NVIDIA-RTX/NRISamples
- bgfx GitHub: https://github.com/bkaradzic/bgfx
- NVRHI license: https://raw.githubusercontent.com/NVIDIA-RTX/NVRHI/main/LICENSE.txt
- NRI license: https://raw.githubusercontent.com/NVIDIA-RTX/NRI/main/LICENSE.txt
- bgfx license: https://raw.githubusercontent.com/bkaradzic/bgfx/master/LICENSE
- D3D12 Work Graphs: https://devblogs.microsoft.com/directx/d3d12-work-graphs/
- DirectX Work Graphs spec: https://microsoft.github.io/DirectX-Specs/d3d/WorkGraphs.html
- Vulkan device-generated commands: https://vulkan.lunarg.com/doc/view/1.4.304.1/mac/antora/features/latest/features/proposals/VK_EXT_device_generated_commands.html
- AMD DGF SDK: https://gpuopen.com/dgf/
- RTX Mega Geometry: https://github.com/NVIDIA-RTX/RTXMG
- D3D12 Shader Execution Reordering: https://devblogs.microsoft.com/directx/ser/
- D3D12 Cooperative Vector: https://devblogs.microsoft.com/directx/cooperative-vector/
- NREL Solar Position Algorithm: https://midcdmz.nlr.gov/spa/
- Khronos `KHR_lights_punctual`: https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_lights_punctual/README.md
- Filament direct and punctual lighting: https://google.github.io/filament/main/filament.html#lighting/directlighting
- Microsoft DXGI waitable swap chains: https://learn.microsoft.com/en-us/windows/uwp/gaming/reduce-latency-with-dxgi-1-3-swap-chains
- Khronos `VK_EXT_present_timing`: https://docs.vulkan.org/refpages/latest/refpages/source/VK_EXT_present_timing.html
- Khronos present-timing proposal: https://docs.vulkan.org/features/latest/features/proposals/VK_EXT_present_timing.html
- Khronos Vulkan present modes: https://docs.vulkan.org/refpages/latest/refpages/source/VkPresentModeKHR.html
- Unreal Engine Smooth Frame Rate project setting: https://dev.epicgames.com/documentation/unreal-engine/smooth-frame-rate?application_version=4.27
- NVIDIA Reflex: https://developer.nvidia.com/performance-rendering-tools/reflex
- NVIDIA low-latency esports aiming study: https://research.nvidia.com/index.php/publication/2021-05_case-study-first-person-aiming-low-latency-esports
- Sandia SPA summary: https://pvpmc.sandia.gov/modeling-guide/1-weather-design-inputs/sun-position/solar-position-algorithm-spa/
- Precomputed Radiance Transfer: https://cseweb.ucsd.edu/~ravir/6998/papers/p527-sloan.pdf
- Deferred Radiance Transfer Volumes, Far Cry 3: https://www.gdcvault.com/play/1015326/Deferred-Radiance-Transfer-Volumes-Global
- Far Cry 3 DRTV slides: https://fileadmin.cs.lth.se/cs/Education/EDAN35/lectures/L10b-Nikolay_DRTV.pdf
- Real-Time Global Illumination using Precomputed Light Field Probes: https://research.nvidia.com/publication/2017-02_real-time-global-illumination-using-precomputed-light-field-probes
- Godot Lightmap GI docs: https://docs.godotengine.org/en/stable/tutorials/3d/global_illumination/using_lightmap_gi.html
- Directional Light Map from the Ground Up: https://agraphicsguynotes.com/posts/directional_light_map_from_the_groud_up/
- Bruneton precomputed atmospheric scattering implementation: https://ebruneton.github.io/precomputed_atmospheric_scattering/
- Unreal Sky Atmosphere docs: https://dev.epicgames.com/documentation/unreal-engine/sky-atmosphere-component-in-unreal-engine

## Windows Lit-Scene Findings (2026-12-24)

Measured on Windows 11 with an RTX 3080 Ti, Debug build. Captures and logs are ignored under `output/windows-bringup/fix3`.

- **Do not call `GetDimensions` on a buffer bound as a D3D12 root SRV.** A root descriptor carries no size, so the shader's light-payload validation failed and the scene drew the magenta error colour. Vulkan was unaffected. Removing the query fixed it (`7ad532a`). Pass element counts through constants instead.
- **A 30,000 lux sun at EV100 0 clips to white.** New projects default to EV100 13; saved projects keep their own value (`a017004`).
- **A fixed shadow depth bias striped a large floor.** Bias now scales with the depth-texel size (`a320c56`).
- After these fixes the default scene shows sky, floor, and cube shadow on both backends, and the two captures differ by at most 1/255. Still weak: low contrast between cube faces, a dark band where the floor ends below the horizon, and no automated test for the default floor.
