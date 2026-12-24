# Renders the default Scene single-sampled and multisampled and proves from the pixels
# that multisampling mixes the colors on both sides of geometry edges. The camera is
# rolled because a level horizon can fall where no sample differs. The caller must have
# set the Editor state aside: this replaces the default project's scene.

# With a project it cannot load the Editor still ends normally and captures its built-in scene.
function Invoke-SceneEditor([scriptblock]$Invoke, [string]$Editor, [string[]]$Arguments, [string]$Label, [int]$TimeoutSeconds) {
    $Result = & $Invoke $Editor $Arguments $Label $TimeoutSeconds
    $Failure = $Result.Output -match "Could not load project" | Select-Object -First 1
    if ($Failure) { throw "$Label did not show the test's scene: $Failure" }
    return $Result
}

function Read-SceneCapture([string]$Path) {
    $Bytes = [System.IO.File]::ReadAllBytes($Path)
    return [PSCustomObject]@{
        Bytes = $Bytes
        Offset = [BitConverter]::ToInt32($Bytes, 10)
        Width = [BitConverter]::ToInt32($Bytes, 18)
        Height = [Math]::Abs([BitConverter]::ToInt32($Bytes, 22))
    }
}

# Pixels of a smoothed capture that are neither a color the single-sampled mesh shows nor
# what the same pixel shows without any mesh.
function Measure-SceneBlendedPixels($Single, $Smoothed, $Background) {
    $O = $Single.Offset; $End = $O + $Single.Width * $Single.Height * 4
    $S = $Single.Bytes; $M = $Smoothed.Bytes; $B = $Background.Bytes
    $MeshColors = @{}
    for ($I = $O; $I -lt $End; $I += 4) {
        if ([Math]::Abs($S[$I] - $B[$I]) -gt 1 -or [Math]::Abs($S[$I + 1] - $B[$I + 1]) -gt 1 -or
            [Math]::Abs($S[$I + 2] - $B[$I + 2]) -gt 1) { $MeshColors[[BitConverter]::ToInt32($S, $I)] = $true }
    }
    $Blended = 0
    for ($I = $O; $I -lt $End; $I += 4) {
        if (([Math]::Abs($M[$I] - $B[$I]) -gt 1 -or [Math]::Abs($M[$I + 1] - $B[$I + 1]) -gt 1 -or
            [Math]::Abs($M[$I + 2] - $B[$I + 2]) -gt 1) -and
            !$MeshColors.ContainsKey([BitConverter]::ToInt32($M, $I))) { ++$Blended }
    }
    return [PSCustomObject]@{ MeshColors = $MeshColors.Count; Blended = $Blended }
}

# Mesh pixels, which differ from the background image, that another capture shows differently.
function Measure-SceneChangedMeshPixels($Expected, $Actual, $Background) {
    if ($Expected.Width -ne $Actual.Width -or $Expected.Height -ne $Actual.Height) {
        throw "Scene captures with different exposure modes do not have the same size."
    }
    $O = $Expected.Offset; $End = $O + $Expected.Width * $Expected.Height * 4
    $E = $Expected.Bytes; $A = $Actual.Bytes; $B = $Background.Bytes
    $Changed = 0
    for ($I = $O; $I -lt $End; $I += 4) {
        $Mesh = $false; $Differs = $false
        foreach ($Channel in 0, 1, 2) {
            if ([Math]::Abs($E[$I + $Channel] - $B[$I + $Channel]) -gt 1) { $Mesh = $true }
            if ([Math]::Abs($E[$I + $Channel] - $A[$I + $Channel]) -gt 1) { $Differs = $true }
        }
        if ($Mesh -and $Differs) { ++$Changed }
    }
    return $Changed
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
    $Seed = Invoke-SceneEditor $Invoke $Editor @("--renderer-$Backend", "--smoke-test", "--project-save-smoke") "$Backend antialiasing scene" $TimeoutSeconds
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
        $Result = Invoke-SceneEditor $Invoke $Editor (@("--renderer-$Backend", "--capture-viewport", "--smoke-test",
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
        $Result = Invoke-SceneEditor $Invoke $Editor (@("--renderer-$Backend", "--capture-viewport", "--smoke-test",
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

    # A diagnostic view's colors are identifiers: multisampling and edge cleanup may move an
    # edge, but must not mix colors. The lit view does, which shows that the check can fail.
    $WithMeshes = [System.IO.File]::ReadAllText($Scene)
    $WithoutMeshes = [regex]::Replace($WithMeshes, '(?m)^MeshRenderer .*\n', '')
    if ($WithoutMeshes -eq $WithMeshes) { throw "The antialiasing scene has no mesh to remove." }
    $Plain = @("--scene-sample-count=1", "--scene-edge-cleanup=none")
    # The images are told apart by their background, so all share one fixed exposure:
    # Automatic meters the scene with meshes and the one without them differently.
    $Project = Join-Path $Output "projects/default.spiralproject"
    $Automatic = [System.IO.File]::ReadAllText($Project)
    $Fixed = $Automatic -replace '(?m)^ExposureMode Automatic$', 'ExposureMode ManualEV100'
    if ($Fixed -eq $Automatic) { throw "The antialiasing project has no automatic exposure to fix." }
    [System.IO.File]::WriteAllText($Project, $Fixed)
    foreach ($View in "lit", "material-id", "geometric-normal", "shadow-caster") {
        $Request = if ($View -eq "lit") { @() } else { @("--scene-debug-view=$View") }
        $Images = foreach ($Shot in @{ Text = $WithoutMeshes; Extra = $Plain },
            @{ Text = $WithMeshes; Extra = $Plain }, @{ Text = $WithMeshes; Extra = @() }) {
            [System.IO.File]::WriteAllText($Scene, $Shot.Text)
            if (Test-Path $CapturePath) { Remove-Item -LiteralPath $CapturePath }
            $Result = Invoke-SceneEditor $Invoke $Editor (@("--renderer-$Backend", "--capture-viewport", "--smoke-test") + $Request + $Shot.Extra) "$Name Scene $View view" $TimeoutSeconds
            if ($Result.TimedOut -or $Result.ExitCode -ne 0 -or !(Test-Path $CapturePath)) {
                throw "$Name Scene $View view capture failed."
            }
            if ($Result.Output -match "SceneExposureCutV1") { throw "$Name Scene $View view did not keep the fixed exposure." }
            Read-SceneCapture $CapturePath
        }
        $Mix = Measure-SceneBlendedPixels $Images[1] $Images[2] $Images[0]
        Write-Host "$Name $View view: $($Mix.MeshColors) mesh colors, $($Mix.Blended) blended pixels with default antialiasing."
        if ($View -eq "lit") {
            if ($Mix.MeshColors -eq 0 -or $Mix.Blended -eq 0) {
                throw "$Name lit view shows no mesh or no blended color, so the diagnostic check proves nothing."
            }
        } elseif ($Mix.MeshColors -eq 0 -or $Mix.Blended -ne 0) {
            throw "$Name $View view is empty or contains blended colors."
        }
        if ($View -ne "lit") {
            # Automatic is the default and first renders the lit view to meter it. The mesh must
            # still show the same identifiers, whatever the exposure.
            [System.IO.File]::WriteAllText($Project, $Automatic)
            Remove-Item -LiteralPath $CapturePath
            $Result = Invoke-SceneEditor $Invoke $Editor (@("--renderer-$Backend", "--capture-viewport", "--smoke-test") + $Request) "$Name Scene $View view with automatic exposure" $TimeoutSeconds
            [System.IO.File]::WriteAllText($Project, $Fixed)
            if ($Result.TimedOut -or $Result.ExitCode -ne 0 -or !(Test-Path $CapturePath)) {
                throw "$Name Scene $View view capture with automatic exposure failed."
            }
            if (!($Result.Output -match "SceneExposureCutV1")) { throw "$Name Scene $View view did not use automatic exposure." }
            $Changed = Measure-SceneChangedMeshPixels $Images[2] (Read-SceneCapture $CapturePath) $Images[0]
            Write-Host "$Name $View view: $Changed mesh pixels change with automatic exposure."
            if ($Changed -ne 0) { throw "$Name $View view depends on the exposure mode." }
        }
    }

    [System.IO.File]::WriteAllText($Project, $Automatic)
    $Result = Invoke-SceneEditor $Invoke $Editor @("--renderer-$Backend", "--smoke-test", "--scene-rendering-settings-smoke") "$Name rendering settings" $TimeoutSeconds
    if ($Result.TimedOut -or $Result.ExitCode -ne 0 -or
        ($Result.Output -join "`n") -notmatch "SceneRenderingSettingsSmokeV1 live=pass undo=pass invalid=rejected saveReload=pass result=pass") {
        throw "$Name rendering settings did not apply live, undo, save and reload."
    }
}
