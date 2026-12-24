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
                [System.IO.File]::WriteAllText($Project[0].FullName,
                    [regex]::Replace($Manifest, '(?m)^SceneAmbientOcclusion \w+', "SceneAmbientOcclusion $Quality"))
                if (Test-Path $CapturePath) { Remove-Item -LiteralPath $CapturePath }
                $Result = Invoke-SceneEditor $Invoke $Editor @("--renderer-$Backend", "--capture-viewport", "--smoke-test",
                    "--scene-sample-count=$Samples") "$Backend ambient occlusion $Quality, sky $Sky, $Samples samples" $TimeoutSeconds
                if ($Result.TimedOut -or $Result.ExitCode -ne 0 -or !(Test-Path $CapturePath)) {
                    throw "$Backend ambient occlusion $Quality capture failed."
                }
                Read-SceneCapture $CapturePath
            }
            $Off = $Images[0].Bytes; $On = $Images[1].Bytes
            $Darker = 0; $Brighter = 0; $Lit = 0
            for ($I = $Images[0].Offset + 1; $I -lt $Off.Length; $I += 4) {
                if ($On[$I] -lt $Off[$I]) { ++$Darker } elseif ($On[$I] -gt $Off[$I]) { ++$Brighter }
                if ($Off[$I] -gt 40) { ++$Lit }
            }
            Write-Host "$Backend ambient occlusion, sky $Sky, $Samples samples: $Darker darker, $Brighter brighter, $Lit lit pixels."
            if ($Lit -eq 0 -or $Brighter -ne 0) { throw "$Backend ambient occlusion shows nothing or brightens pixels." }
            if ($Sky -eq "true" -and $Darker -lt 1000) { throw "$Backend ambient occlusion does not darken light from the sky." }
            if ($Sky -eq "false" -and $Darker -ne 0) { throw "$Backend ambient occlusion darkens direct sunlight." }
        }
    }
}
