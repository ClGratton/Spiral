# Counts the pixels whose light rose in any channel. The captures must come without edge cleanup,
# which picks other neighbors to blend when the contrast changes. The neutral tone map subtracts an
# amount found from the darkest channel, and below level 57 that amount shrinks as the channel falls,
# so rounding can lift another channel there by one level although no light rose; those pixels are
# counted apart. The darkest channel itself never rises without more light.
function Measure-SceneBrighterPixels($Off, $On) {
    $A = $Off.Bytes; $B = $On.Bytes
    $Brighter = 0; $Rounded = 0
    for ($I = $Off.Offset; $I -lt $A.Length; $I += 4) {
        $Rise = [Math]::Max([Math]::Max($B[$I] - $A[$I], $B[$I + 1] - $A[$I + 1]), $B[$I + 2] - $A[$I + 2])
        if ($Rise -le 0) { continue }
        $Before = [Math]::Min([Math]::Min($A[$I], $A[$I + 1]), $A[$I + 2])
        $After = [Math]::Min([Math]::Min($B[$I], $B[$I + 1]), $B[$I + 2])
        if ($Rise -eq 1 -and $Before -lt 57 -and $After -le $Before) { ++$Rounded } else { ++$Brighter }
    }
    return [PSCustomObject]@{ Brighter = $Brighter; Rounded = $Rounded }
}

# Renders the default Scene with ambient occlusion on and off and checks the pixels: it darkens
# a scene lit by the sky, never brightens it, and leaves a scene lit only by the sun byte for
# byte as it was, with and without multisampling. Uses Read-SceneCapture and
# Invoke-SceneEditor from SceneAntialiasing.ps1. The caller must have set the Editor state aside: this replaces the
# default project's scene.
function Assert-SceneAmbientOcclusion([string]$Editor, [string]$Backend, [string]$CapturePath,
    [int]$TimeoutSeconds, [scriptblock]$Invoke) {
    $Output = Split-Path (Split-Path $CapturePath)
    if (!(Test-Path (Join-Path $Output "editor-state-aside"))) { throw "Set the Editor state aside first." }
    foreach ($Part in $script:EditorStateParts) {
        $Path = Join-Path $Output $Part
        if (Test-Path $Path) { Remove-Item -LiteralPath $Path -Recurse -Force }
    }
    $Seed = & $Invoke $Editor @("--renderer-$Backend", "--smoke-test", "--project-save-smoke") "$Backend ambient occlusion scene" $TimeoutSeconds
    $Scene = Join-Path $Output "scenes/sample.spiral"
    if ($Seed.TimedOut -or $Seed.ExitCode -ne 0 -or !(Test-Path $Scene)) { throw "Could not save the ambient occlusion scene." }
    $Project = @($script:EditorStateParts | ForEach-Object { Join-Path $Output $_ } | Where-Object { Test-Path $_ } |
        ForEach-Object { Get-ChildItem $_ -Recurse -File -Filter *.spiralproject })
    if ($Project.Count -ne 1) { throw "Expected one saved project, found $($Project.Count)." }
    $Manifest = [System.IO.File]::ReadAllText($Project[0].FullName)
    if ($Manifest -notmatch '(?m)^SceneAmbientOcclusion medium\r?$') { throw "A new project does not save ambient occlusion as on." }
    # Automatic exposure would answer the darkening by brightening everything.
    $Manifest = [regex]::Replace($Manifest, '(?m)^ExposureMode \w+', 'ExposureMode ManualEV100')
    $Text = [System.IO.File]::ReadAllText($Scene)
    if ($Text -notmatch '(?m)^Environment (\d+) ') { throw "A new scene did not save an Environment record." }
    $Id = $Matches[1]
    foreach ($Samples in 4, 1) {
        foreach ($Sky in "true", "false") {
            [System.IO.File]::WriteAllText($Scene,
                [regex]::Replace($Text, '(?m)^Environment .*$', "Environment $Id $Sky 3 0.1 0.1 0.1 0.266 false 1"))
            $Images = foreach ($Quality in "off", "medium") {
                $Settings = [regex]::Replace($Manifest, '(?m)^SceneAmbientOcclusion \w+', "SceneAmbientOcclusion $Quality")
                if ($Sky -eq "true") { $Settings = [regex]::Replace($Settings, '(?m)^SceneEdgeCleanup \w+', 'SceneEdgeCleanup none') }
                [System.IO.File]::WriteAllText($Project[0].FullName, $Settings)
                if (Test-Path $CapturePath) { Remove-Item -LiteralPath $CapturePath }
                $Result = Invoke-SceneEditor $Invoke $Editor @("--renderer-$Backend", "--capture-viewport", "--smoke-test",
                    "--scene-sample-count=$Samples") "$Backend ambient occlusion $Quality, sky $Sky, $Samples samples" $TimeoutSeconds
                if ($Result.TimedOut -or $Result.ExitCode -ne 0 -or !(Test-Path $CapturePath)) {
                    throw "$Backend ambient occlusion $Quality capture failed."
                }
                Read-SceneCapture $CapturePath
            }
            $Off = $Images[0].Bytes; $On = $Images[1].Bytes
            $Darker = 0; $Lit = 0
            for ($I = $Images[0].Offset + 1; $I -lt $Off.Length; $I += 4) {
                if ($On[$I] -lt $Off[$I]) { ++$Darker }
                if ($Off[$I] -gt 40) { ++$Lit }
            }
            $Rises = Measure-SceneBrighterPixels $Images[0] $Images[1]
            Write-Host "$Backend ambient occlusion, sky $Sky, $Samples samples: $Darker darker, $($Rises.Brighter) brighter, $($Rises.Rounded) rounded up, $Lit lit pixels."
            if ($Lit -eq 0 -or $Rises.Brighter -ne 0 -or $Rises.Rounded -gt $Lit / 100000) { throw "$Backend ambient occlusion shows nothing or brightens pixels." }
            if ($Sky -eq "true" -and $Darker -lt 1000) { throw "$Backend ambient occlusion does not darken light from the sky." }
            if ($Sky -eq "false" -and ![System.Linq.Enumerable]::SequenceEqual([byte[]]$Off, [byte[]]$On)) { throw "$Backend ambient occlusion changes direct sunlight." }
        }
    }
}
