# An automated run must fail when its project, scene or material cannot be loaded, instead of
# going on with the built-in scene. Headless: needs a Debug Editor and no GPU wait.
param(
    [ValidateSet("Debug", "Release", "Dist")]
    [string]$Configuration = "Debug",

    [ValidateRange(1, 3600)]
    [int]$ChildTimeoutSeconds = 180
)

$ErrorActionPreference = "Stop"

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

$Failures = @()
foreach ($Case in @(
        @{ Name = "project"; File = "output/projects/default.spiralproject"; Error = "Could not load project: " },
        @{ Name = "scene"; File = "output/scenes/sample.spiral"; Error = "Could not load project scene: " },
        @{ Name = "material"; File = "output/assets/PrototypeDefault.spiralmat"; Error = "Could not load project material: " })) {
    $File = Join-Path $Work $Case.File
    $Good = [System.IO.File]::ReadAllBytes($File)
    [System.IO.File]::WriteAllText($File, "damaged`n")
    $Result = Invoke-Case @() "Damaged $($Case.Name)"
    $Log = $Result.Output -join "`n"
    if ($Result.TimedOut -or $Result.ExitCode -eq 0 -or !$Log.Contains($Case.Error) -or !$Log.Contains("Automated run stopped:")) {
        $Failures += "$($Case.Name) (exit code $($Result.ExitCode))"
    }
    if ([System.IO.File]::ReadAllText($File) -cne "damaged`n") { $Failures += "$($Case.Name) was overwritten" }
    [System.IO.File]::WriteAllBytes($File, $Good)
}
if ($Failures) { throw "A damaged project did not stop the run: $($Failures -join ', ')." }
$Control = Invoke-Case @() "Repaired project"
if ($Control.TimedOut -or $Control.ExitCode -ne 0) { throw "The repaired project did not load." }
Write-Host "ProjectLoadFailureV1 project=stopped scene=stopped material=stopped repaired=pass result=pass"
