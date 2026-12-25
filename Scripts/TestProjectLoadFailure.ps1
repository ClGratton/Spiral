# An automated run must fail when its project, scene or material cannot be loaded, instead of
# going on with the built-in scene. A person keeps the window, and nothing is written over.
# Headless: needs a Debug Editor and no GPU wait.
param(
    [ValidateSet("Debug", "Release", "Dist")]
    [string]$Configuration = "Debug",

    [ValidateRange(1, 3600)]
    [int]$ChildTimeoutSeconds = 180
)

$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "IsolatedEditorState.ps1")
$EditorStateRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
Save-EditorState $EditorStateRoot
try {

$Root = Resolve-Path (Join-Path $PSScriptRoot "..")
. (Join-Path $PSScriptRoot "InvokeBoundedProcess.ps1")
$Editor = Join-Path $Root "bin/$Configuration-windows-x86_64/Editor/Editor.exe"
if (!(Test-Path $Editor)) { throw "Editor executable not found: $Editor" }

# The default project is relative to the working directory, so this one has its own.
$Work = Join-Path $Root "output/project-load-failure"
if (Test-Path $Work) { Remove-Item -LiteralPath $Work -Recurse -Force }
New-Item -ItemType Directory -Force $Work | Out-Null

function Invoke-Case([string[]]$Arguments, [string]$Label) {
    # The child starts in the process directory, which Push-Location does not change.
    $Previous = [Environment]::CurrentDirectory
    [Environment]::CurrentDirectory = $Work
    try {
        return Invoke-BoundedProcess -FilePath $Editor -Arguments (@("--headless", "--smoke-test") + $Arguments) -Label $Label -TimeoutSeconds $ChildTimeoutSeconds
    } finally { [Environment]::CurrentDirectory = $Previous }
}

$Seed = Invoke-Case @("--project-save-smoke") "Project load failure seed"
if ($Seed.TimedOut -or $Seed.ExitCode -ne 0) { throw "Could not save the project to damage." }

function Get-ProjectHashes {
    return (@("projects", "scenes", "assets") | ForEach-Object { Get-ChildItem (Join-Path $Work "output/$_") -Recurse -File } |
        Sort-Object FullName | ForEach-Object { "$($_.FullName) $((Get-FileHash $_.FullName).Hash)" }) -join "`n"
}

$Failures = @()
foreach ($Case in @(
        @{ Name = "project"; File = "output/projects/default.spiralproject"; Error = "Could not load project: " },
        @{ Name = "scene"; File = "output/scenes/sample.spiral"; Error = "Could not load project scene: " },
        @{ Name = "material"; File = "output/assets/PrototypeDefault.spiralmat"; Error = "Could not load project material: " })) {
    $File = Join-Path $Work $Case.File
    $Good = [System.IO.File]::ReadAllBytes($File)
    [System.IO.File]::WriteAllText($File, "damaged`n")
    $Before = Get-ProjectHashes
    $Result = Invoke-Case @() "Damaged $($Case.Name)"
    $Log = $Result.Output -join "`n"
    if ($Result.TimedOut -or $Result.ExitCode -eq 0 -or !$Log.Contains($Case.Error) -or !$Log.Contains("Automated run stopped:")) {
        $Failures += "$($Case.Name) (exit code $($Result.ExitCode))"
    }
    # A run that names a folder for recovery copies stands for a person (EditorLayer::InitializeRecovery).
    $Attended = Invoke-Case @("--editor-recovery-root=$(Join-Path $Work 'Recovery')") "Damaged $($Case.Name), attended"
    if ($Attended.TimedOut -or $Attended.ExitCode -ne 0 -or !($Attended.Output -join "`n").Contains($Case.Error)) {
        $Failures += "$($Case.Name), attended (exit code $($Attended.ExitCode))"
    }
    if ((Get-ProjectHashes) -cne $Before) { $Failures += "the project was changed by a damaged $($Case.Name)" }
    [System.IO.File]::WriteAllBytes($File, $Good)
}
if ($Failures) { throw "A damaged project did not stop the run: $($Failures -join ', ')." }
$Control = Invoke-Case @() "Repaired project"
if ($Control.TimedOut -or $Control.ExitCode -ne 0) { throw "The repaired project did not load." }
Write-Host "ProjectLoadFailureV1 project=stopped scene=stopped material=stopped attended=window-kept-files-untouched repaired=pass result=pass"
} finally { Restore-EditorState $EditorStateRoot }
