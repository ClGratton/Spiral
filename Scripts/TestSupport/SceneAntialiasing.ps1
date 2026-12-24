# Renders the default Scene single-sampled and multisampled and proves from the pixels
# that multisampling mixes the colors on both sides of geometry edges. The camera is
# rolled because a level horizon can fall where no sample differs. The caller must have
# set the Editor state aside: this replaces the default project's scene.
function Read-SceneCapture([string]$Path) {
    $Bytes = [System.IO.File]::ReadAllBytes($Path)
    return [PSCustomObject]@{
        Bytes = $Bytes
        Offset = [BitConverter]::ToInt32($Bytes, 10)
        Width = [BitConverter]::ToInt32($Bytes, 18)
        Height = [Math]::Abs([BitConverter]::ToInt32($Bytes, 22))
    }
}

function Measure-SceneAntialiasing($Single, $Multi) {
    if ($Single.Width -ne $Multi.Width -or $Single.Height -ne $Multi.Height) {
        throw "Scene captures at different sample counts do not have the same size."
    }
    $W = $Single.Width; $S = $Single.Bytes; $M = $Multi.Bytes; $O = $Single.Offset
    $Changed = 0; $Mixed = 0
    for ($Y = 1; $Y -lt $Single.Height - 1; ++$Y) {
        for ($X = 1; $X -lt $W - 1; ++$X) {
            $I = $O + ($Y * $W + $X) * 4 + 1 # green
            if ([Math]::Abs([int]$S[$I] - [int]$M[$I]) -le 8) { continue }
            ++$Changed
            $Low = 255; $High = 0
            foreach ($Row in -1, 0, 1) {
                foreach ($Column in -1, 0, 1) {
                    $V = $S[$I + ($Row * $W + $Column) * 4]
                    if ($V -lt $Low) { $Low = $V }
                    if ($V -gt $High) { $High = $V }
                }
            }
            if ($M[$I] -ge $Low - 2 -and $M[$I] -le $High + 2) { ++$Mixed }
        }
    }
    return [PSCustomObject]@{ Changed = $Changed; Mixed = $Mixed }
}

# Pixels on a visible edge of the single-sampled image. The pixels an antialiasing step must
# change are a share of these, so the demand is the same at every viewport size.
function Get-SceneEdgePixels($Single) {
    $W = $Single.Width; $S = $Single.Bytes; $O = $Single.Offset
    $Edges = 0
    for ($Y = 1; $Y -lt $Single.Height - 1; ++$Y) {
        for ($X = 1; $X -lt $W - 1; ++$X) {
            $I = $O + ($Y * $W + $X) * 4 + 1 # green
            if ([Math]::Abs([int]$S[$I] - [int]$S[$I + 4]) -gt 16 -or
                [Math]::Abs([int]$S[$I] - [int]$S[$I + $W * 4]) -gt 16) { ++$Edges }
        }
    }
    return $Edges
}

# Enough edge pixels changed, and nearly all to a mix of their neighbors.
function Test-SceneAntialiasing($Edges, [int]$EdgePixels, [double]$Share) {
    return $EdgePixels -gt 0 -and $Edges.Changed -ge $Share * $EdgePixels -and
        $Edges.Mixed -ge 0.9 * $Edges.Changed
}

function Assert-SceneAntialiasing([string]$Editor, [string]$Backend, [string]$CapturePath,
    [int]$TimeoutSeconds, [scriptblock]$Invoke) {
    # Start from an empty default project: earlier smokes leave their own scene state.
    $Output = Split-Path (Split-Path $CapturePath)
    if (!(Test-Path (Join-Path $Output "editor-state-aside"))) { throw "Set the Editor state aside first." }
    foreach ($Part in $script:EditorStateParts) {
        $Path = Join-Path $Output $Part
        if (Test-Path $Path) { Remove-Item -LiteralPath $Path -Recurse -Force }
    }
    $Seed = & $Invoke $Editor @("--renderer-$Backend", "--smoke-test", "--project-save-smoke") "$Backend antialiasing scene" $TimeoutSeconds
    $Scene = Join-Path $Output "scenes/sample.spiral"
    if ($Seed.TimedOut -or $Seed.ExitCode -ne 0 -or !(Test-Path $Scene)) { throw "Could not save the antialiasing scene." }
    $Text = [System.IO.File]::ReadAllText($Scene)
    $Rolled = [regex]::Replace($Text, '(?m)^Transform 1 .*$', 'Transform 1 0 0 0 0.3 1.6 -4.4 11 -6 20 1 1 1')
    if ($Rolled -eq $Text) { throw "The antialiasing scene has no camera transform to roll." }
    [System.IO.File]::WriteAllText($Scene, $Rolled)
    $Name = if ($Backend -eq "vulkan") { "Vulkan" } else { "D3D12" }
    $Captures = @{}
    foreach ($Samples in 1, 2, 4) {
        if (Test-Path $CapturePath) { Remove-Item -LiteralPath $CapturePath }
        # Four samples is the default, so it is requested by saying nothing.
        $Request = if ($Samples -eq 4) { @() } else { @("--scene-sample-count=$Samples") }
        $Result = & $Invoke $Editor (@("--renderer-$Backend", "--capture-viewport", "--smoke-test",
            "--scene-viewport-render-graph-smoke", "--scene-edge-cleanup=none") + $Request) "$Name Scene at $Samples samples" $TimeoutSeconds
        $Log = $Result.Output -join "`n"
        if ($Result.TimedOut -or $Result.ExitCode -ne 0 -or !(Test-Path $CapturePath)) {
            throw "$Name Scene capture at $Samples samples failed."
        }
        if ($Log -notmatch "SceneMultisamplingV1 backend=$Name samples=$Samples " -or
            $Log -notmatch "SceneViewportRenderGraphV1 backend=$Name .+comparator=exact-byte-pass") {
            throw "$Name Scene did not render and compare its graph at $Samples samples."
        }
        $Captures[$Samples] = Read-SceneCapture $CapturePath
    }
    $EdgePixels = Get-SceneEdgePixels $Captures[1]
    # Measured at 532x513 and 850x613 on both backends: 2x changes 0.032 of the edge
    # pixels, 4x 0.076, CMAA2 after 4x 0.077 and FXAA after 4x 0.053.
    foreach ($Samples in 2, 4) {
        $Edges = Measure-SceneAntialiasing $Captures[1] $Captures[$Samples]
        Write-Host "$Name Scene at $Samples samples: $($Edges.Changed) changed pixels, $($Edges.Mixed) between their neighbors, $EdgePixels edge pixels."
        if (!(Test-SceneAntialiasing $Edges $EdgePixels (0.015 * $Samples))) {
            throw "$Name Scene at $Samples samples did not antialias geometry edges."
        }
    }
    # The default is multisampling and CMAA2 together, so it is requested by saying nothing.
    # Each cleanup is compared with the same multisampled image without it.
    foreach ($Cleanup in "cmaa2", "fxaa") {
        Remove-Item -LiteralPath $CapturePath
        $Request = if ($Cleanup -eq "cmaa2") { @() } else { @("--scene-edge-cleanup=$Cleanup") }
        $Result = & $Invoke $Editor (@("--renderer-$Backend", "--capture-viewport", "--smoke-test",
            "--scene-viewport-render-graph-smoke") + $Request) "$Name Scene with $Cleanup" $TimeoutSeconds
        $Log = $Result.Output -join "`n"
        if ($Result.TimedOut -or $Result.ExitCode -ne 0 -or !(Test-Path $CapturePath) -or
            $Log -notmatch "SceneRenderingSettingsV1 backend=$Name samples=4 cleanup=$Cleanup " -or
            $Log -notmatch "SceneViewportRenderGraphV1 backend=$Name .+tone-map,spatial-antialiasing,.+comparator=exact-byte-pass") {
            throw "$Name Scene did not run $Cleanup after 4x multisampling."
        }
        $Edges = Measure-SceneAntialiasing $Captures[4] (Read-SceneCapture $CapturePath)
        Write-Host "$Name Scene with $Cleanup after 4 samples: $($Edges.Changed) changed pixels, $($Edges.Mixed) between their neighbors."
        if (!(Test-SceneAntialiasing $Edges $EdgePixels $(if ($Cleanup -eq "cmaa2") { 0.05 } else { 0.035 }))) {
            throw "$Name Scene edges were not cleaned up by $Cleanup."
        }
    }

    $Result = & $Invoke $Editor @("--renderer-$Backend", "--smoke-test", "--scene-rendering-settings-smoke") "$Name rendering settings" $TimeoutSeconds
    if ($Result.TimedOut -or $Result.ExitCode -ne 0 -or
        ($Result.Output -join "`n") -notmatch "SceneRenderingSettingsSmokeV1 live=pass undo=pass invalid=rejected saveReload=pass result=pass") {
        throw "$Name rendering settings did not apply live, undo, save and reload."
    }
}
