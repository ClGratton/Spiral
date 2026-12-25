# Runs Scripts/TestEditorFabImport.sh on Windows (headless, in a temporary directory), then reopens the
# projects its panel imports saved (one material, then several) in an unfocused off-screen window, and
# captures the viewport.
param(
    [string]$Editor = "",
    [string]$Bash = "$env:ProgramFiles/Git/bin/bash.exe",
    [string]$OutputDirectory = "output/fab-import",
    [ValidateRange(60, 3600)]
    [int]$TimeoutSeconds = 900
)

$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "IsolatedEditorState.ps1")
$EditorStateRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
Save-EditorState $EditorStateRoot
try {
$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
. (Join-Path $PSScriptRoot "InvokeBoundedProcess.ps1")

if (!$Editor) { $Editor = Join-Path $Root "bin/Debug-windows-x86_64/Editor/Editor.exe" }
foreach ($Required in @($Editor, $Bash)) {
    if (!(Test-Path $Required)) { throw "Required program not found: $Required" }
}
$Output = Join-Path $Root $OutputDirectory
New-Item -ItemType Directory -Force $Output | Out-Null
$Capture = Join-Path $Root "output/captures/editor-viewport.bmp"
$Reopens = @(
    @{ Name = "imported-model-d3d12"; Project = "uiproject"; Arguments = @() },
    @{ Name = "several-materials-d3d12"; Project = "severalproject"; Arguments = @() },
    @{ Name = "several-materials-vulkan"; Project = "severalproject"; Arguments = @("--renderer-vulkan") }
)

$SavedLocalAppData = $env:LOCALAPPDATA
$SavedKeep = $env:SPIRAL_KEEP_SMOKE_ARTIFACTS
$SmokeRoot = $null
Push-Location $Root
try {
    $env:SPIRAL_KEEP_SMOKE_ARTIFACTS = "1"
    $Script = (Join-Path $PSScriptRoot "TestEditorFabImport.sh").Replace("\", "/")
    $Smoke = Invoke-BoundedProcess -FilePath $Bash -Arguments @($Script, $Editor.Replace("\", "/")) `
        -Label "Fab import smoke" -TimeoutSeconds $TimeoutSeconds
    $Smoke.Output | Out-File -Encoding utf8 (Join-Path $Output "smoke.log")
    $Kept = $Smoke.Output | Select-String "^Preserved Fab import smoke artifacts: (.+)$" | Select-Object -Last 1
    if ($Kept) { $SmokeRoot = $Kept.Matches[0].Groups[1].Value }
    if ($Smoke.TimedOut -or $Smoke.ExitCode -ne 0 -or !($Smoke.Output -match "^EditorFabImportTestV5 .*result=pass$")) {
        throw "The Fab import smoke failed; see $Output/smoke.log and $SmokeRoot"
    }

    $env:LOCALAPPDATA = (Join-Path $SmokeRoot "cache").Replace("/", "\")
    Add-Type -AssemblyName System.Drawing
    foreach ($Case in $Reopens) {
        $Image = Join-Path $Output "$($Case.Name).png"
        foreach ($Path in @($Capture, $Image)) {
            if (Test-Path $Path) { Remove-Item -LiteralPath $Path }
        }
        $Project = Join-Path $SmokeRoot "$($Case.Project)/ui.spiralproject"
        # The first frames are drawn before the panels have their size, so the capture waits.
        $Reopen = Invoke-BoundedProcess -FilePath $Editor -Label $Case.Name -TimeoutSeconds 120 `
            -Arguments (@("--capture-viewport", "--capture-viewport-frame=20", "--smoke-test", "--project-save-smoke", "--project=$Project") + $Case.Arguments)
        $Reopen.Output | Out-File -Encoding utf8 (Join-Path $Output "$($Case.Name).log")
        if ($Reopen.TimedOut -or $Reopen.ExitCode -ne 0 -or !(Test-Path $Capture)) {
            throw "The imported project did not reopen and capture; see $Output/$($Case.Name).log"
        }
        $Bitmap = [System.Drawing.Bitmap]::new($Capture)
        try { $Bitmap.Save($Image, [System.Drawing.Imaging.ImageFormat]::Png) } finally { $Bitmap.Dispose() }
    }

    Remove-Item -LiteralPath $SmokeRoot -Recurse -Force
    Write-Host "Fab import smoke passed; captures: $Output"
} finally {
    $env:LOCALAPPDATA = $SavedLocalAppData
    $env:SPIRAL_KEEP_SMOKE_ARTIFACTS = $SavedKeep
    Pop-Location
}
} finally { Restore-EditorState $EditorStateRoot }
