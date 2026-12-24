# Renders the default Scene with its saved Environment record edited and checks the pixels:
# sky off shows the camera's background colour, and haze moves distant ground toward the sky
# above the horizon. Uses the functions of SceneAntialiasing.ps1. The caller must have
# set the Editor state aside: this replaces the default project's scene.
function Assert-SceneEnvironment([string]$Editor, [string]$Backend, [string]$CapturePath,
    [int]$TimeoutSeconds, [scriptblock]$Invoke) {
    $Output = Split-Path (Split-Path $CapturePath)
    if (!(Test-Path (Join-Path $Output "editor-state-aside"))) { throw "Set the Editor state aside first." }
    foreach ($Part in $script:EditorStateParts) {
        $Path = Join-Path $Output $Part
        if (Test-Path $Path) { Remove-Item -LiteralPath $Path -Recurse -Force }
    }
    $Seed = Invoke-SceneEditor $Invoke $Editor @("--renderer-$Backend", "--smoke-test", "--project-save-smoke") "$Backend environment scene" $TimeoutSeconds
    $Scene = Join-Path $Output "scenes/sample.spiral"
    if ($Seed.TimedOut -or $Seed.ExitCode -ne 0 -or !(Test-Path $Scene)) { throw "Could not save the environment scene." }
    $Text = [System.IO.File]::ReadAllText($Scene)
    # A pure red background cannot be confused with sky or ground.
    $Text = [regex]::Replace($Text, '(?m)^BackgroundColor .*$', 'BackgroundColor 1 0 0')
    $Text = [regex]::Replace($Text, '(?m)^(Camera \d+ \S+ \S+ \S+ \S+) .*$', '$1 1 0 0')
    if ($Text -notmatch '(?m)^Environment (\d+) ') { throw "A new scene did not save an Environment record." }
    $Id = $Matches[1]
    $Views = [ordered]@{
        "default"     = "true 3 0.1 0.1 0.1 0.266 true 1"
        "sky-off"     = "false 3 0.1 0.1 0.1 0.266 true 1"
        "haze-off"    = "true 3 0.1 0.1 0.1 0.266 false 1"
        "haze-strong" = "true 3 0.1 0.1 0.1 0.266 true 20"
        "hazy-air"    = "true 10 0.1 0.1 0.1 0.266 true 1"
    }
    $Captures = @{}
    foreach ($View in $Views.Keys) {
        [System.IO.File]::WriteAllText($Scene,
            [regex]::Replace($Text, '(?m)^Environment .*$', "Environment $Id $($Views[$View])"))
        if (Test-Path $CapturePath) { Remove-Item -LiteralPath $CapturePath }
        $Result = Invoke-SceneEditor $Invoke $Editor @("--renderer-$Backend", "--capture-viewport", "--smoke-test") "$Backend environment $View" $TimeoutSeconds
        if ($Result.TimedOut -or $Result.ExitCode -ne 0 -or !(Test-Path $CapturePath)) {
            throw "$Backend environment $View capture failed."
        }
        Copy-Item -LiteralPath $CapturePath -Destination (Join-Path (Split-Path $CapturePath) "environment-$Backend-$View.bmp")
        $Captures[$View] = Read-SceneCapture $CapturePath
    }

    # Rows count from the top of the image; pixels are stored as BGRA.
    $First = $Captures["sky-off"]
    $TopDown = [BitConverter]::ToInt32($First.Bytes, 22) -lt 0
    $Pixel = {
        param($Capture, [int]$X, [int]$Row)
        $Y = if ($TopDown) { $Row } else { $Capture.Height - 1 - $Row }
        $I = $Capture.Offset + ($Y * $Capture.Width + $X) * 4
        return @([int]$Capture.Bytes[$I + 2], [int]$Capture.Bytes[$I + 1], [int]$Capture.Bytes[$I])
    }
    $X = 4
    $Back = & $Pixel $First $X 2
    if ($Back[0] -lt 100 -or $Back[1] -gt 40 -or $Back[2] -gt 40) { throw "$Backend sky off does not show the red camera background: $Back" }
    $Sky = & $Pixel $Captures["default"] $X 2
    if ($Sky[2] -le $Sky[0]) { throw "$Backend default sky is not blue above: $Sky" }

    # With the sky off the first pixel that is not background is the far edge of the ground.
    $Horizon = 2
    while ($Horizon -lt $First.Height - 12) {
        $P = & $Pixel $First $X $Horizon
        if ([Math]::Abs($P[0] - $Back[0]) + [Math]::Abs($P[1] - $Back[1]) + [Math]::Abs($P[2] - $Back[2]) -gt 12) { break }
        ++$Horizon
    }
    if ($Horizon -ge $First.Height - 12) { throw "$Backend environment scene has no ground." }
    $Distance = @{}
    foreach ($View in "haze-off", "default", "haze-strong") {
        $Above = & $Pixel $Captures[$View] $X ($Horizon - 3)
        $Far = & $Pixel $Captures[$View] $X ($Horizon + 3)
        $Distance[$View] = [Math]::Abs($Far[0] - $Above[0]) + [Math]::Abs($Far[1] - $Above[1]) + [Math]::Abs($Far[2] - $Above[2])
        Write-Host "$Backend environment ${View}: horizon row $Horizon, far ground $Far, sky above $Above, difference $($Distance[$View])."
    }
    if (!($Distance["haze-off"] -ge $Distance["default"] -and $Distance["default"] -gt $Distance["haze-strong"] -and
        $Distance["haze-off"] - $Distance["haze-strong"] -ge 12)) {
        throw "$Backend haze did not move distant ground toward the sky: off=$($Distance['haze-off']) default=$($Distance['default']) strong=$($Distance['haze-strong'])"
    }
}
