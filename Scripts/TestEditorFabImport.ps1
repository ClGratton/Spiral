# Runs Scripts/TestEditorFabImport.sh on Windows (headless, in a temporary directory), then reopens the
# project its panel import saved on D3D12, in an unfocused off-screen window, and captures the viewport.
param(
    [string]$Editor = "",
    [string]$Bash = "$env:ProgramFiles/Git/bin/bash.exe",
    [string]$OutputDirectory = "output/fab-import",
    [ValidateRange(60, 3600)]
    [int]$TimeoutSeconds = 900
)

$ErrorActionPreference = "Stop"
$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
. (Join-Path $PSScriptRoot "InvokeBoundedProcess.ps1")

if (!$Editor) { $Editor = Join-Path $Root "bin/Debug-windows-x86_64/Editor/Editor.exe" }
foreach ($Required in @($Editor, $Bash)) {
    if (!(Test-Path $Required)) { throw "Required program not found: $Required" }
}
$Output = Join-Path $Root $OutputDirectory
New-Item -ItemType Directory -Force $Output | Out-Null
$Capture = Join-Path $Root "output/captures/editor-viewport.bmp"
$Image = Join-Path $Output "imported-model-d3d12.png"
foreach ($Path in @($Capture, $Image)) {
    if (Test-Path $Path) { Remove-Item -LiteralPath $Path }
}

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
    $Project = Join-Path $SmokeRoot "uiproject/ui.spiralproject"
    $Reopen = Invoke-BoundedProcess -FilePath $Editor -Label "Imported project on D3D12" -TimeoutSeconds 120 `
        -Arguments @("--capture-viewport", "--smoke-test", "--project-save-smoke", "--project=$Project")
    $Reopen.Output | Out-File -Encoding utf8 (Join-Path $Output "reopen-d3d12.log")
    if ($Reopen.TimedOut -or $Reopen.ExitCode -ne 0 -or !(Test-Path $Capture)) {
        throw "The imported project did not reopen and capture on D3D12; see $Output/reopen-d3d12.log"
    }
    Add-Type -AssemblyName System.Drawing
    $Bitmap = [System.Drawing.Bitmap]::new($Capture)
    try { $Bitmap.Save($Image, [System.Drawing.Imaging.ImageFormat]::Png) } finally { $Bitmap.Dispose() }

    Remove-Item -LiteralPath $SmokeRoot -Recurse -Force
    Write-Host "Fab import smoke passed; capture: $Image"
} finally {
    $env:LOCALAPPDATA = $SavedLocalAppData
    $env:SPIRAL_KEEP_SMOKE_ARTIFACTS = $SavedKeep
    Pop-Location
}
