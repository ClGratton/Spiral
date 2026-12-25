param(
    [ValidateSet("Debug", "Release", "Dist")]
    [string]$Configuration = "Debug",

    [ValidateSet("vs2022", "gmake", "gmake2")]
    [string]$Action = "vs2022",

    [ValidateRange(1, 3600)]
    [int]$ChildTimeoutSeconds = 180
)

$ErrorActionPreference = "Stop"
$Root = Resolve-Path (Join-Path $PSScriptRoot "..")

& (Join-Path $PSScriptRoot "Build.ps1") -Configuration $Configuration -Action $Action
. (Join-Path $PSScriptRoot "InvokeBoundedProcess.ps1")
. (Join-Path $PSScriptRoot "IsolatedEditorState.ps1")
. (Join-Path $PSScriptRoot "VulkanValidation.ps1")
Save-EditorState $Root
try {
[void](Enable-VulkanValidation)

$OutputSuffix = if ($Action -like "gmake*") { "-$Action" } else { "" }
$Executable = Join-Path $Root "bin\$Configuration-windows-x86_64$OutputSuffix\Editor\Editor.exe"
if (!(Test-Path $Executable)) {
    throw "Vulkan smoke executable was not found: $Executable"
}

# A project created by this run, so its settings are the current defaults and not
# those of a default project left behind by an earlier version.
$NewProjectRoot = Join-Path $Root "output/projects/vulkan-smoke"
if (Test-Path $NewProjectRoot) { Remove-Item -LiteralPath $NewProjectRoot -Recurse }
$NewProject = "--project=" + (Join-Path $NewProjectRoot "New.spiralproject")

$VulkanResult = Invoke-VulkanSmoke -FilePath $Executable -Arguments @($NewProject, "--vulkan-render-smoke", "--frame-lifecycle-telemetry-smoke", "--renderer-capability-smoke", "--color-pipeline-settings-smoke", "--scene-raster-preparation-smoke", "--scene-viewport-render-graph-smoke", "--vulkan-rhi-core-smoke", "--vulkan-rhi-indexed-draw-smoke", "--vulkan-scene-viewport-raster-smoke", "--rhi-buffer-transition-smoke", "--rhi-completion-smoke", "--rhi-timestamp-query-smoke", "--rhi-queue-dependency-smoke", "--rhi-buffer-ownership-smoke", "--rhi-texture-ownership-smoke", "--rhi-resource-ownership-smoke", "--rhi-resource-state-smoke", "--rhi-texture-upload-smoke", "--rhi-sampled-table-smoke", "--rhi-fixed-structured-buffer-smoke", "--render-graph-execution-smoke") -Label "Editor Vulkan render smoke" -TimeoutSeconds $ChildTimeoutSeconds
$Output = $VulkanLog = $VulkanResult.Output
if ($VulkanResult.TimedOut) {
    throw "Vulkan render smoke timed out after $ChildTimeoutSeconds seconds."
}
if ($VulkanResult.ExitCode -ne 0) {
    throw "Vulkan render smoke failed with exit code $($VulkanResult.ExitCode)."
}

$DetachedResult = Invoke-VulkanSmoke -FilePath $Executable -Arguments @("--vulkan-render-smoke", "--ui-viewports", "--ui-viewport-smoke") -Label "Editor Vulkan detached-window smoke" -TimeoutSeconds $ChildTimeoutSeconds
if ($DetachedResult.TimedOut -or $DetachedResult.ExitCode -ne 0) { throw "Vulkan detached-window smoke failed." }
$DetachedLog = $DetachedResult.Output -join "`n"
foreach ($Marker in @("UiViewportsV1 backend=Vulkan viewport=\d+ created", "UiViewportsV1 backend=Vulkan viewport=\d+ destroyed", "Vulkan swapchain recreated after window resize", "Renderer shutdown")) {
    if ($DetachedLog -notmatch $Marker) { throw "Vulkan detached-window smoke did not emit required marker: $Marker" }
}

$SurfaceResult = Invoke-VulkanSmoke -FilePath $Executable -Arguments @("--vulkan-render-smoke", "--vulkan-scene-viewport-raster-smoke", "--scene-surface-basis-material-id-smoke") -Label "Dedicated Vulkan surface-basis smoke" -TimeoutSeconds $ChildTimeoutSeconds
if ($SurfaceResult.TimedOut -or $SurfaceResult.ExitCode -ne 0) {
    throw "Dedicated Vulkan surface-basis smoke failed."
}
$SurfaceLog = $SurfaceResult.Output -join "`n"
if (($SurfaceLog -notmatch 'SceneSurfaceBasisMaterialIdV1 backend=Vulkan invocation=dedicated productionPSMain=preserved authoredNormal=1,2,3-normalized scale=1.3,0.7,2 rotationDegrees=0,0,23') -or
    ($SurfaceLog -notmatch 'expectedDirection=-?[0-9]+(?:\.[0-9]+)?,-?[0-9]+(?:\.[0-9]+)?,-?[0-9]+(?:\.[0-9]+)? readback=[0-9]+,[0-9]+,[0-9]+ expected=[0-9]+,[0-9]+,[0-9]+ tolerance=4 materialId=1 normalTransform=S\^-1\*R interface=production-scene retention=exact-graph-token result=pass')) {
    throw "Dedicated Vulkan surface-basis smoke did not prove oblique normal transformation and material-ID readback."
}

$PbrResult = Invoke-VulkanSmoke -FilePath $Executable -Arguments @("--vulkan-render-smoke", "--vulkan-scene-viewport-raster-smoke", "--scene-basic-pbr-material-id-smoke") -Label "Dedicated Vulkan basic-PBR smoke" -TimeoutSeconds $ChildTimeoutSeconds
if ($PbrResult.TimedOut -or $PbrResult.ExitCode -ne 0) {
    throw "Dedicated Vulkan basic-PBR smoke failed."
}
$PbrLog = $PbrResult.Output -join "`n"
if ($PbrLog -notmatch 'SceneBasicPbrMaterialIdV2 backend=Vulkan productionPSMain=exercised brdf=GGX-Smith-Schlick-Burley materialIds=stable rowZero=error view=per-pixel-view-space lighting=typed-directional-lux sceneLights=consumed hdr=float32-before-pre-exposed-finite-storage retention=exact-graph-token result=pass') {
    throw "Dedicated Vulkan basic-PBR smoke did not prove the production BRDF/material-ID contract."
}

$DirectLightResult = Invoke-VulkanSmoke -FilePath $Executable -Arguments @("--vulkan-render-smoke", "--vulkan-scene-viewport-raster-smoke", "--scene-photometric-direct-light-smoke") -Label "Dedicated Vulkan photometric direct-light smoke" -TimeoutSeconds $ChildTimeoutSeconds
if ($DirectLightResult.TimedOut -or $DirectLightResult.ExitCode -ne 0) {
    throw "Dedicated Vulkan photometric direct-light smoke failed."
}
$DirectLightLog = $DirectLightResult.Output -join "`n"
if ($DirectLightLog -notmatch 'ScenePhotometricDirectLightingV1 backend=Vulkan productionPSMain=exercised types=directional-point-spot units=lux-lumens color=Rec709-luminance-normalized point=lm-over-4pi spot=flux-normalized-squared-cosine distance=inverse-square-smooth-range clusters=bounded-csr direction=emission-forward hdr=independent-half-pass ldr=independent-pass overflow=0 retention=exact-graph-token result=pass') {
    throw "Dedicated Vulkan photometric direct-light smoke did not prove production directional/point/spot evaluation."
}

$DiagnosticResult = Invoke-VulkanSmoke -FilePath $Executable -Arguments @("--vulkan-render-smoke", "--vulkan-scene-viewport-raster-smoke", "--scene-debug-visualization-smoke", "--scene-viewport-render-graph-smoke") -Label "Dedicated Vulkan debug-visualization smoke" -TimeoutSeconds $ChildTimeoutSeconds
if ($DiagnosticResult.TimedOut -or $DiagnosticResult.ExitCode -ne 0 -or
    ($DiagnosticResult.Output -join "`n") -notmatch 'SceneDiagnosticEdgesV1 backend=Vulkan samples=4 meshPixels=\d+ blendedPixels=0 result=pass') {
    throw "Dedicated Vulkan debug-visualization smoke did not prove unblended diagnostic colors at 4x multisampling."
}

$ShadowResult = Invoke-VulkanSmoke -FilePath $Executable -Arguments @("--vulkan-render-smoke", "--vulkan-scene-viewport-raster-smoke", "--scene-shadow-map-smoke") -Label "Dedicated Vulkan shadow-map smoke" -TimeoutSeconds $ChildTimeoutSeconds
if ($ShadowResult.TimedOut -or $ShadowResult.ExitCode -ne 0) {
    throw "Dedicated Vulkan shadow-map smoke failed."
}
$ShadowLog = $ShadowResult.Output -join "`n"
if ($ShadowLog -notmatch 'SceneShadowMapVisualV1 backend=Vulkan fixture=receiver-plus-offset-caster light=directional-30deg resolution=1024 stabilization=texel-snapped filter=3x3-pcf casterToggle=component target=32,24 targetBrightness=\d+,\d+ darkerPixels=[1-9]\d* maximumDelta=[1-9]\d* controlDelta=\d+ depthOnly=production-pass finalColor=readback-differential result=pass') {
    throw "Dedicated Vulkan shadow-map smoke did not prove final-color shadow response."
}

$SkyResult = Invoke-VulkanSmoke -FilePath $Executable -Arguments @("--vulkan-render-smoke", "--vulkan-scene-viewport-raster-smoke", "--scene-sky-atmosphere-smoke") -Label "Dedicated Vulkan sky-atmosphere smoke" -TimeoutSeconds $ChildTimeoutSeconds
if ($SkyResult.TimedOut -or $SkyResult.ExitCode -ne 0) {
    throw "Dedicated Vulkan sky-atmosphere smoke failed."
}
$SkyLog = $SkyResult.Output -join "`n"
if ($SkyLog -notmatch 'SceneSkyAtmosphereVisualV1 backend=Vulkan model=Hillaire2020 turbidity=3 groundAlbedo=0.1 sun=first-directional angularRadiusDegrees=0.266 exposureEV100=11 skyDome=production-pass diffuseIrradiance=first-order-zonal ormOcclusion=indirect-only upper=\d+,\d+,\d+ upperBrightness=[1-9]\d* ground=\d+,\d+,\d+ groundBrightness=\d+ sunPeak=[1-9]\d* sunPixel=\d+,\d+ sunHdrSaturatedPixels=[1-9]\d* totalHdrSaturatedPixels=[1-9]\d* surfaceAmbientBrightness=[1-9]\d*,\d+ skyModelError=\S+ hdrFinite=pass resize=pass result=pass') {
    throw "Dedicated Vulkan sky-atmosphere smoke did not prove finite production sky, sun disk, ground response, and resize survival."
}

$PayloadResult = Invoke-VulkanSmoke -FilePath $Executable -Arguments @("--vulkan-render-smoke", "--vulkan-scene-viewport-raster-smoke", "--scene-light-payload-smoke") -Label "Dedicated Vulkan light-payload smoke" -TimeoutSeconds $ChildTimeoutSeconds
if ($PayloadResult.TimedOut -or $PayloadResult.ExitCode -ne 0) {
    throw "Dedicated Vulkan light-payload smoke failed."
}
$PayloadLog = $PayloadResult.Output -join "`n"
if ($PayloadLog -notmatch 'SceneLightPayloadV3 backend=Vulkan layout=versioned-uint4 records=directional-point-spot-prepared tables=global-csr-local preExposure=header-scale cpuGpu=exact-pass copy=graph staging=cpu-write gpu=structured-copydest slots=4 allocations=2 reuses=1 retention=exact-graph-token productionPSMain=separate lightingEvaluation=not-exercised result=pass') {
    throw "Dedicated Vulkan light-payload smoke did not prove exact payload readback and graph-token slot reuse."
}

foreach ($Candidate in @("inter-frame", "submission-gate")) {
    $PacingResult = Invoke-VulkanSmoke -FilePath $Executable -Arguments @("--vulkan-render-smoke", "--smooth-frametime-candidate-smoke", "--smooth-frametime-candidate=$Candidate", "--smooth-frametime-target-fps=5") -Label "Vulkan Smooth Frametime $Candidate" -TimeoutSeconds $ChildTimeoutSeconds
    if ($PacingResult.TimedOut -or $PacingResult.ExitCode -ne 0) { throw "Vulkan Smooth Frametime $Candidate smoke failed." }
    $PacingLog = $PacingResult.Output -join "`n"
    $CandidateMarker = if ($Candidate -eq "inter-frame") { "InterFrame" } else { "SubmissionGate" }
    if (($PacingLog -notmatch "SmoothFrametimeCandidateSmokeV1 backend=NVRHI Vulkan") -or ($PacingLog -notmatch "candidate=$CandidateMarker")) { throw "Vulkan pacing smoke did not emit candidate telemetry for $Candidate." }
    if ($Candidate -eq "submission-gate" -and $PacingLog -notmatch "SmoothFrametimeNativeV1 backend=Vulkan candidate=SubmissionGate control=pre-vkQueueSubmit") { throw "Vulkan submission-gate smoke did not prove the pre-submit seam." }
    # The Editor decides how long each frame took and checks every wait; see FramePacingSmoke.h.
    if ($PacingLog -notmatch "SmoothFrametimeScriptedFramesV1 backend=NVRHI Vulkan candidate=$CandidateMarker waited=4 late=1 onTime=\d+ .+ result=pass") { throw "Vulkan pacing smoke did not check its scripted frames for $Candidate." }
    if ($Candidate -eq "submission-gate" -and ($PacingLog -notmatch "releaseToSubmitMs=\d" -or $PacingLog -match "releaseToSubmitMs=-")) { throw "Vulkan submission gate waited after the native submit." }
}

foreach ($TargetChange in @(@{ Name = "below"; NewTarget = 2; Frames = "waited=4 late=1" }, @{ Name = "above"; NewTarget = 1000; Frames = "waited=1 late=4" })) {
    $ChangeResult = Invoke-VulkanSmoke -FilePath $Executable -Arguments @("--vulkan-render-smoke", "--smooth-frametime-candidate-smoke", "--smooth-frametime-target-change-smoke", "--smooth-frametime-candidate=inter-frame", "--smooth-frametime-target-fps=5", "--smooth-frametime-target-change-fps=$($TargetChange.NewTarget)") -Label "Vulkan Smooth Frametime target change $($TargetChange.Name)" -TimeoutSeconds $ChildTimeoutSeconds
    if ($ChangeResult.TimedOut -or $ChangeResult.ExitCode -ne 0) { throw "Vulkan Smooth Frametime target-change $($TargetChange.Name) smoke failed." }
    $ChangeLog = $ChangeResult.Output -join "`n"
    if (($ChangeLog -notmatch "SmoothFrametimeTargetChangeV1 state=published oldTargetFps=5") -or ($ChangeLog -notmatch "newTargetFps=$($TargetChange.NewTarget).+firstControlPoint=next-valid-frame-boundary") -or ($ChangeLog -notmatch "targetChange=applied.+newTargetFps=$($TargetChange.NewTarget)")) { throw "Vulkan target-change smoke did not prove the live policy transition for $($TargetChange.Name)." }
    if ($ChangeLog -notmatch "SmoothFrametimeScriptedFramesV1 backend=NVRHI Vulkan candidate=InterFrame $($TargetChange.Frames) onTime=(\d+) .+ result=pass") { throw "Vulkan target-change smoke did not check its scripted frames for $($TargetChange.Name)." }
    if ($TargetChange.Name -eq "below") {
        # The Editor requires RequestedTargetCadence for the scripted times of every frame, and for the real times of those that arrived on time.
        if ($Matches[1] -eq "0") { Write-Host "Vulkan: this computer was too slow to deliver a frame on time, so the limiter was checked with the scripted times only." }
    } else {
        $Match = [regex]::Match($ChangeLog, "frame=(\d+).+effectiveLimiter=(CpuActiveWork|GpuWork|VulkanFifoPresent|Unresolved).+limitingSourceFrame=(\d+|unavailable)")
        if (!$Match.Success -or $ChangeLog -match "effectiveLimiter=RequestedTargetCadence" -or ($Match.Groups[2].Value -eq "Unresolved" -and $Match.Groups[3].Value -ne "unavailable") -or ($Match.Groups[2].Value -ne "Unresolved" -and [UInt64]$Match.Groups[3].Value -ne ([UInt64]$Match.Groups[1].Value - 1))) { throw "Vulkan above-target smoke did not report a source-qualified non-target result aligned to its cadence interval." }
    }
}

# Every see-through frame of this run is also compared with the direct reference recording.
$TransparencyResult = Invoke-VulkanSmoke -FilePath $Executable -Arguments @($NewProject, "--vulkan-render-smoke", "--scene-transparency-smoke", "--scene-viewport-render-graph-smoke") -Label "Editor Vulkan transparency smoke" -TimeoutSeconds $ChildTimeoutSeconds
$TransparencyLog = $TransparencyResult.Output -join "`n"
if ($TransparencyResult.TimedOut -or $TransparencyResult.ExitCode -ne 0 `
    -or $TransparencyLog -notmatch 'SceneTransparencyReadbackV1 backend=Vulkan settings=msaa4-cmaa2,fxaa,none oracle=hand-computed-and-opaque-renders result=pass' `
    -or $TransparencyLog -notmatch 'SceneViewportRenderGraphV1 backend=Vulkan .+raster,transparency,tone-map,.+comparator=exact-byte-pass') {
    throw "Vulkan transparency smoke failed with exit code $($TransparencyResult.ExitCode)."
}

$InlineRecordingResult = Invoke-VulkanSmoke -FilePath $Executable -Arguments @($NewProject, "--vulkan-render-smoke", "--scene-raster-preparation-smoke", "--scene-viewport-render-graph-smoke", "--frame-task-single-thread") -Label "Editor Vulkan inline recording smoke" -TimeoutSeconds $ChildTimeoutSeconds
$InlineRecordingLog = $InlineRecordingResult.Output
if ($InlineRecordingResult.TimedOut) {
    throw "Vulkan inline recording smoke timed out after $ChildTimeoutSeconds seconds."
}
if ($InlineRecordingResult.ExitCode -ne 0) {
    throw "Vulkan inline recording smoke failed with exit code $($InlineRecordingResult.ExitCode)."
}

$RequiredMarkers = @(
    "NVRHI Vulkan device created on adapter:",
    "Selected Vulkan adapter:",
    "Vulkan capability profile: Phase 3 Vulkan Bootstrap Presentation V1, qualification=Bootstrap",
    "Vulkan capability state: Timeline Synchronization advertised=yes, enabled=yes, implemented=yes",
    "Vulkan capability state: Timestamps advertised=yes, enabled=yes, implemented=yes, exercised=no",
    "Vulkan capability state: Debug Markers advertised=",
    "Vulkan capability state: Buffer Device Address advertised=",
    "Vulkan debug-marker extension:",
    "Editor renderer capability diagnostics ready: profile=Phase 3 Vulkan Bootstrap Presentation V1, qualification=Bootstrap",
    "Renderer capability group: group=Phase3FrameTimingV1, profile=Phase 3 Frame Timing V1, preferredPath=GpuTimestamps, selectedPath=CpuSteadyClock, implemented=yes, exercised=no",
    "Renderer capability group: group=Phase3TransientResourcesV1, profile=Phase 3 Transient Resources V1, preferredPath=PlacedAliasedTransient, selectedPath=NonAliasedGpuRetiredPool, implemented=yes, exercised=no",
    "Editor renderer capability group exercised: group=Phase3FrameTimingV1, profile=Phase 3 Frame Timing V1, preferredPath=GpuTimestamps",
    "Editor renderer capability group exercised: group=Phase3TransientResourcesV1, profile=Phase 3 Transient Resources V1, preferredPath=PlacedAliasedTransient, selectedPath=NonAliasedGpuRetiredPool, implemented=yes, exercised=yes, qualification=Presentation, deviceQualification=Bootstrap",
    "Renderer initialized with backend: NVRHI Vulkan",
    "FrameLifecycleTelemetryV1 backend=NVRHI Vulkan frame=",
    "gpuCompletion=observed completedFrame=",
    "mandatoryWaits=vulkan-acquire+fence",
    "Vulkan swapchain and ImGui presentation initialized",
    "Vulkan render smoke requested window resize",
    "Vulkan swapchain recreated after window resize",
    "Vulkan render smoke verified native ImGui presentation after resize",
    "RHIBufferTransitionSmokeV1 backend=Vulkan, invalid=rejected, lifecycle=pass, submission=pass, result=pass",
    "RHICompletionSmokeV1 backend=Vulkan, tokenValidation=pass, query=nonblocking-",
    "RHITimestampQuerySmokeV1 backend=Vulkan, allocation=pass, periodNanoseconds=",
    "RHIQueueDependencySmokeV1 backend=Vulkan,",
    "RHIBufferOwnershipSmokeV1 backend=Vulkan,",
    "RHITextureOwnershipSmokeV1 backend=Vulkan,",
    "RHIResourceOwnershipSmokeV1 backend=Vulkan, owned=pass, null=rejected, result=pass",
    "RHIResourceStateSmokeV1 backend=Vulkan, initial=pass, pending=hidden, invalid=rejected, submission=pass, final=pass, result=pass",
    "VulkanRHICoreV1",
    "lifecycle=pass, cpuMapNone=pass, markers=executed-balanced",
    "VulkanRHIIndexedDrawV1 package=pass reflection=pass pipeline=pass constants=pass draw=pass submit=pass readback=pass interior=pass background=pass"
    "RHIVertexStrideV1 backend=Vulkan attributes=4 stride=44 fetch=exact result=pass"
    "RHIFixedStructuredBufferV1 backend=Vulkan declaration=exact pixel=t0-space3-uint4 stride=16 malformedReflection=rejected malformedBuffer=rejected missing=rejected wrongUsage=rejected pipelineInvalidation=rejected-stale coexistence=sampled-table-preserved readback=33,82,154,255 expected=33,82,154,255 result=pass"
    "VulkanCompletionHistoryV1 issued="
    "VulkanSceneViewportRasterV1 snapshot=pass artifact=pass pipeline=pass raster=pass readback=pass geometry=pass background=pass resize=pass"
    "SceneArtifactSnapshotContinuityV1 backend=Vulkan publication=after-prepare inFlight=retained-generation-rendered nextFrame=new-generation-prepared"
    "VulkanSceneOutputCaptureV1 outputGeneration="
    "VulkanSceneOutputHandoffV1 producer=pass"
    "SceneRasterPreparationV1 mode=parallel task=Frame.PrepareSceneRaster worker="
    "ScenePhotometricLightPublicationV2 backend=Vulkan directional=1 local=1 directionalUnit=lux localUnit=lm snapshot=typed grid=typed effectiveExposureEV100=0 exposureScale=1 shaderConsumption=production-PSMain result=pass"
    "SceneShadowMapV1 backend=Vulkan"
    "stabilization=texel-snapped filter=3x3-pcf"
    "receiverExclusions=deferred graphLabel=Scene-Primary-Directional-Shadow-Map result=pass"
    "SceneSkyAtmosphereV1 backend=Vulkan model=Hillaire2020"
    "skyDome=procedural-fullscreen diffuseIrradiance=first-order-zonal graphLabel=Scene-Sky-Atmosphere result=pass"
    "SceneViewportRenderGraphV1 backend=Vulkan passes=8 labels=light-payload-copy,primary-directional-shadow-map,clear,sky-atmosphere,raster,tone-map,spatial-antialiasing,output-handoff execution=pass reference=direct comparator=exact-byte-pass",
    "SceneViewportRenderGraphV1 backend=Vulkan passes=13 labels=light-payload-copy,primary-directional-shadow-map,ambient-occlusion-geometry,ambient-occlusion,ambient-occlusion-denoise,clear,sky-atmosphere,raster,exposure-metering,tone-map,spatial-antialiasing,debug-overlay,output-handoff execution=pass reference=direct comparator=exact-byte-pass"
    "SceneColorPipelineV2 backend=Vulkan sceneLinear=pre-exposed-finite-RGBA16F exposurePlacement=before-storage toneMapExposure=none finiteClamp=65504 manualExposureEV100=13"
    "ScenePreExposedHdrV1 backend=Vulkan placement=before-RGBA16F scale=exp2-negative-EV toneMapExposure=none finiteClamp=65504 hdrEV2=exact-half doubleApplication=rejected finiteEverywhere=pass singleApplication=pass result=pass"
    "SceneExposureControlV1 backend=Vulkan ev100=-2,0,+2 graph=exact-byte-pass monotonic=pass constants=immutable-retained-cached"
    "calibrated=camera-fnumber-shutter-iso-pass"
    "calibratedCache=same-ev-distinct-settings-pass"
    "ColorPipelineSettingsSmokeV1 default=pass bounds=pass nonfinite=pass v3Migration=pass v4GradingMigration=pass v5SaveReopen=pass historyUndoRedo=pass restoreFailureAtomic=pass rendererPublication=pass"
    "v6Calibration=pass"
    "orderIndependent=pass"
    "roundTripPrecision=pass"
    "ScenePostToneMapGradingV1 backend=Vulkan identity=pass controls=saturation-contrast order=after-tone-map graph=exact-byte-pass constants=immutable-retained-cached result=pass"
    "SceneMeshGpuIntegrationV1 backend=Vulkan snapshot=pass resolver=pass cache=pass indexFormat=UInt32 baseVertex=0"
    "SceneMaterialTextureIntegrationV1 backend=Vulkan material=immutable texture=sRGB-base-color sampler=declared table=bound mips=implicit fallbacks=semantic retained=exact-raster-token result=pass"
    "SceneMaterialTextureShaderReadbackV1 backend=Vulkan roles=exact-pass colorSpace=sRGB-linear-pass samplers=declared-pass mip1=pass missing=semantic-defaults-pass invalid=error-resource-pass retention=exact-token-pass result=pass"
    "SceneNormalMapReadbackV1 backend=Vulkan cases=13 oracle=positions-and-uvs result=pass",
    "SceneReliefReadbackV1 backend=Vulkan cases=6 reference=modelled-dome result=pass",
    "SceneAmbientOcclusionReadbackV1 backend=Vulkan scenes=5 reference=cpu-ray-traced result=pass",
    "SceneExposureReadbackV1 backend=Vulkan samples=4,1 flats=7"
    "exposureMode=Automatic"
    "SceneMaterialSlotReadbackV1 backend=Vulkan mesh=one materials=opaque,cut-out,two-sided-mapped result=pass"
    "ProductionRenderGraphRetirementV1 backend=Vulkan"
    "RenderGraphTimestampScopesV1 backend=Vulkan"
    "RendererGpuTimingV1 backend=NVRHI Vulkan"
)

$JoinedLog = $VulkanLog -join "`n"
$PresentationResult = Invoke-VulkanSmoke -FilePath $Executable -Arguments @("--renderer-vulkan", "--presentation-policy-smoke") -Label "Editor Vulkan presentation-policy smoke" -TimeoutSeconds $ChildTimeoutSeconds
if ($PresentationResult.TimedOut -or $PresentationResult.ExitCode -ne 0) { throw "Vulkan presentation-policy smoke failed." }
$PresentationLog = $PresentationResult.Output -join "`n"
if ($PresentationLog -notmatch 'PresentationPolicySmokeV1 state=tearing-resolved requested=TearingAllowed\s+capability=(?:immediate-supported|immediate-unsupported|fifo-required-by-vulkan)\s+actual=Vulkan(?:Immediate|Fifo)\s+fallback=.*?\s+generation=\d+\s+effectiveFrame=\d+' -or
    $PresentationLog -notmatch 'PresentationPolicySmokeV1 state=stable-request generation=\d+\s+resize=requested restore=Synchronized' -or
    $PresentationLog -notmatch 'PresentationPolicySmokeV1 state=pass requested=Synchronized\s+capability=(?:fifo-supported|fifo-required-by-vulkan)\s+actual=VulkanFifo\s+fallback=.*?\s+generation=(\d+)\s+effectiveFrame=\d+\s+lastPresentGeneration=\1\s+lastPresentFrame=\d+\s+resize=pass imgui=pass present=pass') {
    throw "Vulkan presentation-policy smoke did not prove ordered transition, stable FIFO fallback, resize, and final synchronized ImGui/present survival."
}
foreach ($Marker in $RequiredMarkers) {
    if (!$JoinedLog.Contains($Marker)) {
        throw "Vulkan render smoke did not emit required marker: $Marker"
    }
}
$CompletionHistoryMatch = [regex]::Match($JoinedLog, 'VulkanCompletionHistoryV1 issued=(\d+) compacted=(\d+) live=(\d+) failed=(\d+) incomplete=(\d+) result=pass')
if (!$CompletionHistoryMatch.Success) {
    throw "Vulkan render smoke did not publish VulkanCompletionHistoryV1 diagnostics."
}
$HistoryIssued = [uint64]$CompletionHistoryMatch.Groups[1].Value
$HistoryCompacted = [uint64]$CompletionHistoryMatch.Groups[2].Value
$HistoryLive = [uint64]$CompletionHistoryMatch.Groups[3].Value
$HistoryFailed = [uint64]$CompletionHistoryMatch.Groups[4].Value
$HistoryIncomplete = [uint64]$CompletionHistoryMatch.Groups[5].Value
if ($HistoryCompacted -lt 8 -or $HistoryIssued -ne ($HistoryCompacted + $HistoryLive) -or
    $HistoryLive -gt 8 -or $HistoryFailed -gt $HistoryCompacted -or $HistoryIncomplete -gt $HistoryLive) {
    throw "Vulkan completion history marker did not prove bounded internally consistent history."
}
$CompletionGenerationMatches = [regex]::Matches($JoinedLog, 'completionSwapchainGeneration=(\d+)')
if ($CompletionGenerationMatches.Count -eq 0 -or
    !($CompletionGenerationMatches | Where-Object { [uint64]$_.Groups[1].Value -ge 2 })) {
    throw "Vulkan render smoke did not observe GPU completion for a post-resize swapchain generation."
}
if ($JoinedLog -notmatch 'FrameLifecycleTelemetryV1 backend=NVRHI Vulkan frame=\d+ phases=frame-start,input-sample,input-simulation,render-submission,present-begin,present-end .*mandatoryWaits=vulkan-acquire\+fence') {
    throw "Vulkan render smoke did not prove the ordered input-sample lifecycle boundary while retaining mandatory acquire/fence waits."
}
$InputLatencyMatch = [regex]::Match($JoinedLog, 'FrameLifecycleTelemetryV1 backend=NVRHI Vulkan frame=(\d+).*?inputLatencySourceFrame=(\d+).*?inputToSimulationMs=([0-9.eE+-]+).*?inputToSubmitMs=([0-9.eE+-]+).*?inputToPresentMs=([0-9.eE+-]+).*?inputToDisplay=unavailable clickToPhoton=unavailable', [Text.RegularExpressions.RegexOptions]::Singleline)
if (!$InputLatencyMatch.Success -or [uint64]$InputLatencyMatch.Groups[2].Value -ne [uint64]$InputLatencyMatch.Groups[1].Value -or [double]$InputLatencyMatch.Groups[3].Value -lt 0.0 -or [double]$InputLatencyMatch.Groups[4].Value -lt [double]$InputLatencyMatch.Groups[3].Value -or [double]$InputLatencyMatch.Groups[5].Value -lt [double]$InputLatencyMatch.Groups[4].Value) {
    throw "Vulkan render smoke did not publish ordered exact-frame input-to-simulation/submit/Present intervals."
}
if ($JoinedLog -notmatch 'RenderGraphRecordingV1 backend=Vulkan mode=worker workerPasses=2 overlap=(yes|no) submitted=8 result=pass') {
    throw "Vulkan render smoke did not prove the parallel RenderGraph recording marker."
}
$RetirementMatches = [regex]::Matches($JoinedLog, 'ProductionRenderGraphRetirementV1 backend=Vulkan frame=\d+ passes=8 cpuWaitBetween=no pending=\d+ result=pass')
if ($RetirementMatches.Count -lt 2) {
    throw "Vulkan render smoke did not prove asynchronous RenderGraph retirement across consecutive frames."
}
$TimestampScopeMatches = [regex]::Matches($JoinedLog, 'RenderGraphTimestampScopesV1 backend=Vulkan frame=\d+ scopes=8 raw=ready cpuWaitBetween=no result=pass')
if ($TimestampScopeMatches.Count -lt 2) {
    throw "Vulkan render smoke did not prove completion-gated raw timestamp scopes across consecutive frames."
}
$GpuTimingMatches = [regex]::Matches($JoinedLog, 'RendererGpuTimingV1 backend=NVRHI Vulkan frame=\d+ passes=13 wholeMs=[0-9]+(?:\.[0-9]+)? status=Ready capability=GpuTimestamps result=pass')
if ($GpuTimingMatches.Count -lt 1) {
    throw "Vulkan render smoke did not publish exact-frame GPU durations and promote the exercised capability path."
}
$InlineRecordingJoinedLog = $InlineRecordingLog -join "`n"
if (($InlineRecordingJoinedLog -notmatch 'SceneRasterPreparationV1 mode=single-thread task=Frame.PrepareSceneRaster worker=caller') -or ($InlineRecordingJoinedLog -notmatch 'RenderGraphRecordingV1 backend=Vulkan mode=inline workerPasses=2 overlap=no submitted=13 result=pass') -or ($InlineRecordingJoinedLog -notmatch 'SceneViewportRenderGraphV1 backend=Vulkan passes=13 labels=light-payload-copy,primary-directional-shadow-map,ambient-occlusion-geometry,ambient-occlusion,ambient-occlusion-denoise,clear,sky-atmosphere,raster,exposure-metering,tone-map,spatial-antialiasing,debug-overlay,output-handoff execution=pass reference=direct comparator=exact-byte-pass') -or ($InlineRecordingJoinedLog -notmatch 'ProductionRenderGraphRetirementV1 backend=Vulkan frame=\d+ passes=13 cpuWaitBetween=no pending=\d+ result=pass')) {
    throw "Vulkan inline recording smoke did not preserve the deterministic recording and exact-byte viewport markers."
}
if ($JoinedLog -notmatch 'RHICompletionSmokeV1 backend=Vulkan, tokenValidation=pass, query=nonblocking-(incomplete|complete), wait=pass, reuse=pass, result=pass') {
    throw "Vulkan render smoke did not prove completion-token retirement and recording reuse."
}
if ($JoinedLog -notmatch 'RHITimestampQuerySmokeV1 backend=Vulkan, allocation=pass, periodNanoseconds=[0-9]+(?:\.[0-9]+)?, writeResolve=pass, pending=pass, readback=pass, reuse=retired-pass, destruction=retained-pass, result=pass') {
    throw "Vulkan render smoke did not prove native timestamp allocation, resolve, retirement, reuse, and destruction."
}
if ($JoinedLog -notmatch 'RenderGraphExecutionSmokeV1 backend=Vulkan, barriers=3, callbacks=ordered-pass, undeclared=rejected, submission=pass, topology=(independent-copy|graphics-fallback), dependency=(gpu-wait|ordered-elided), readback=pass, reuse=retired-same-context, result=pass') {
    throw "Vulkan render smoke did not prove topology-adaptive RenderGraph queue execution, readback, and aggregate retirement."
}
if ($JoinedLog -notmatch 'RenderGraphTransientAllocationSmokeV1 backend=Vulkan, mode=NonAliasedGpuRetiredPool, lifetime=compatible-sequential-pass, estimatedLogicalAllocatedBytes=64, estimatedLogicalPooledBytes=64, retirement=exact-token-pass, reuse=retired-pass, result=pass') {
    throw "Vulkan render smoke did not prove transient lifetime allocation, exact-token retirement, and pooled reuse."
}
if ($JoinedLog -notmatch 'RHIQueueDependencySmokeV1 backend=Vulkan, copy=(independent|graphics-fallback), compute=(independent|graphics-fallback), copyToGraphics=(gpu-wait|ordered-elided), graphicsToCompute=(gpu-wait|ordered-elided), cpuWaitBetween=no, queueLocal=yes, sharedResources=(rejected|permitted-or-elided), retirement=pass, result=pass') {
    throw "Vulkan smoke did not prove topology-adaptive queue-local dependency retirement."
}
if ($JoinedLog -notmatch 'RHIBufferOwnershipSmokeV1 backend=Vulkan, mode=(independent, release=accepted, acquire=gpu-wait, cpuWaitBetween=no, bytes=pass, finalOwner=Copy, finalState=CopySource, recovery=pass, retirement=pass, result=pass|graphics-fallback, transfer=rejected, pending=no, result=pass)') {
    throw "Vulkan smoke did not prove topology-adaptive buffer ownership transfer or truthful fallback rejection."
}
if ($JoinedLog -notmatch 'RHITextureOwnershipSmokeV1 backend=Vulkan, mode=(independent, release=accepted, acquire=gpu-wait, cpuWaitBetween=no, bytes=pass, finalOwner=Copy, finalState=CopySource, recovery=pass, retirement=pass, result=pass|graphics-fallback, transfer=rejected, pending=no, result=pass)') {
    throw "Vulkan smoke did not prove topology-adaptive texture ownership transfer or truthful fallback rejection."
}
$DiagnosticsPattern = "Editor renderer capability diagnostics rendered: profile=Phase 3 Vulkan Bootstrap Presentation V1, adapter=.+, qualification=Bootstrap, formats=[1-9][0-9]*, features=13, groups=2, candidates=[1-9][0-9]*"
if ($JoinedLog -notmatch $DiagnosticsPattern) {
    throw "Vulkan render smoke did not emit a complete editor capability diagnostics marker."
}
if ($JoinedLog -notmatch 'VulkanSceneOutputCaptureV1 outputGeneration=[2-9][0-9]* capture=pass') {
    throw "Vulkan render smoke did not capture the post-resize renderer-owned Scene output."
}
if ($JoinedLog -notmatch 'VulkanSceneOutputHandoffV1 producer=pass outputGeneration=[2-9][0-9]* descriptor=registered descriptorGeneration=[2-9][0-9]* imgui=queued present=pass swapchainGeneration=[2-9][0-9]*') {
    throw "Vulkan render smoke did not prove post-resize ImGui consumption and swapchain presentation of the Scene output."
}

. (Join-Path $PSScriptRoot "TestSupport/SceneAntialiasing.ps1")
Assert-SceneAntialiasing $Executable "vulkan" (Join-Path $Root "output/captures/editor-viewport.bmp") $ChildTimeoutSeconds {
    param($FilePath, $Arguments, $Label, $Timeout)
    Invoke-VulkanSmoke -FilePath $FilePath -Arguments $Arguments -Label $Label -TimeoutSeconds $Timeout
}
. (Join-Path $PSScriptRoot "TestSupport/SceneAmbientOcclusion.ps1")
Assert-SceneAmbientOcclusion $Executable "vulkan" (Join-Path $Root "output/captures/editor-viewport.bmp") $ChildTimeoutSeconds {
    param($FilePath, $Arguments, $Label, $Timeout)
    Invoke-VulkanSmoke -FilePath $FilePath -Arguments $Arguments -Label $Label -TimeoutSeconds $Timeout
}
. (Join-Path $PSScriptRoot "TestSupport/SceneEnvironment.ps1")
Assert-SceneEnvironment $Executable "vulkan" (Join-Path $Root "output/captures/editor-viewport.bmp") $ChildTimeoutSeconds {
    param($FilePath, $Arguments, $Label, $Timeout)
    Invoke-VulkanSmoke -FilePath $FilePath -Arguments $Arguments -Label $Label -TimeoutSeconds $Timeout
}

Write-Host "Vulkan render smoke passed: $Configuration ($Action)"
} finally {
    Restore-VulkanValidation
    Restore-EditorState $Root
}

& (Join-Path $PSScriptRoot "TestRendererStartFailure.ps1") -Configuration $Configuration -Action $Action -Backend Vulkan -ChildTimeoutSeconds $ChildTimeoutSeconds
