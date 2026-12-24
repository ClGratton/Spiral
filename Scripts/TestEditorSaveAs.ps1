# Save Project As leaves nothing behind: runs the headless Fab import script, keeps its
# imported project and lets the Editor copy it, rename the original away and use the copy.
param(
    [string]$Editor = "",
    [string]$Bash = "$env:ProgramFiles/Git/bin/bash.exe",
    [string]$OutputDirectory = "output/save-as",
    [ValidateRange(60, 3600)]
    [int]$TimeoutSeconds = 900
)

$ErrorActionPreference = "Stop"
$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
. (Join-Path $PSScriptRoot "InvokeBoundedProcess.ps1")
if (!$Editor) { $Editor = Join-Path $Root "bin/Debug-windows-x86_64/Editor/Editor.exe" }
$Output = Join-Path $Root $OutputDirectory
New-Item -ItemType Directory -Force $Output | Out-Null

$SavedLocalAppData = $env:LOCALAPPDATA
$SavedKeep = $env:SPIRAL_KEEP_SMOKE_ARTIFACTS
$SmokeRoot = $null
$Work = Join-Path ([IO.Path]::GetTempPath()) "spiral-save-as-$PID"
Push-Location $Root
try {
    $env:SPIRAL_KEEP_SMOKE_ARTIFACTS = "1"
    $Script = (Join-Path $PSScriptRoot "TestEditorFabImport.sh").Replace("\", "/")
    $Smoke = Invoke-BoundedProcess -FilePath $Bash -Arguments @($Script, $Editor.Replace("\", "/")) `
        -Label "Fab import smoke" -TimeoutSeconds $TimeoutSeconds 6>$null
    $Smoke.Output | Out-File -Encoding utf8 (Join-Path $Output "fab-smoke.log")
    $Kept = $Smoke.Output | Select-String "^Preserved Fab import smoke artifacts: (.+)$" | Select-Object -Last 1
    if ($Kept) { $SmokeRoot = $Kept.Matches[0].Groups[1].Value }
    if ($Smoke.ExitCode -ne 0 -or !$SmokeRoot) { throw "The Fab import smoke failed; see $Output/fab-smoke.log" }

    New-Item -ItemType Directory -Force $Work | Out-Null
    Copy-Item -Recurse (Join-Path $SmokeRoot "uiproject") (Join-Path $Work "Original")
    $env:LOCALAPPDATA = (Join-Path $SmokeRoot "cache").Replace("/", "\")
    $Run = Invoke-BoundedProcess -FilePath $Editor -Label "Save As test" -TimeoutSeconds 180 `
        -Arguments @("--headless", "--project=$(Join-Path $Work 'Original/ui.spiralproject')",
            "--editor-recovery-root=$(Join-Path $Work 'Recovery')", "--editor-recovery-test=save-as:$Work") 6>$null
    $Run.Output | Out-File -Encoding utf8 (Join-Path $Output "save-as.log")
    if ($Run.TimedOut -or $Run.ExitCode -ne 0 -or !($Run.Output -match "SaveAsTestV1 result=pass")) {
        $Run.Output | Select-String "Save As test failed|\[error\]" | Select-Object -Last 5 | Write-Host
        throw "The Save As test failed; see $Output/save-as.log"
    }
    Write-Host "Save As test passed; log: $Output/save-as.log"
} finally {
    $env:LOCALAPPDATA = $SavedLocalAppData
    $env:SPIRAL_KEEP_SMOKE_ARTIFACTS = $SavedKeep
    Pop-Location
    foreach ($Folder in @($Work, $SmokeRoot)) {
        if ($Folder -and (Test-Path $Folder)) { Remove-Item -LiteralPath $Folder -Recurse -Force }
    }
}
