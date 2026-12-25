# Automatic exposure as the user meets it:
#   1. every scene image after a load, cut, mode switch, pause or first light, read back as
#      shown, on D3D12 and Vulkan;
#   2. each Automatic field of Project Settings through the real menu in a private ImGui
#      context, with undo, redo, save and reload;
#   3. the external color-pipeline command with the automatic fields, undo, redo, save and a
#      second session.
param(
    [ValidateSet("Debug", "Release", "Dist")]
    [string]$Configuration = "Debug",

    [ValidateRange(1, 3600)]
    [int]$ChildTimeoutSeconds = 240
)

$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "IsolatedEditorState.ps1")
$EditorStateRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
Save-EditorState $EditorStateRoot
try {
$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
. (Join-Path $PSScriptRoot "InvokeBoundedProcess.ps1")
$Editor = Join-Path $Root "bin/$Configuration-windows-x86_64/Editor/Editor.exe"
if (!(Test-Path $Editor)) { throw "Editor executable not found: $Editor" }
# Child processes start in the process directory, which Set-Location does not change.
$PreviousDirectory = [Environment]::CurrentDirectory
[Environment]::CurrentDirectory = $Root
$Projects = Join-Path $Root "output/projects/exposure"
if (Test-Path $Projects) { Remove-Item -LiteralPath $Projects -Recurse }
$Control = Join-Path $Root "output/exposure-control"
if (Test-Path $Control) { Remove-Item -LiteralPath $Control -Recurse }
$Session = $null
try {
    foreach ($Backend in "d3d12", "vulkan") {
        $Result = Invoke-BoundedProcess -FilePath $Editor -Arguments @("--renderer-$Backend", "--exposure-cut-smoke", "--project=$(Join-Path $Projects "$Backend/New.spiralproject")") -Label "$Backend exposure cuts" -TimeoutSeconds $ChildTimeoutSeconds
        if ($Result.TimedOut -or $Result.ExitCode -ne 0 -or ($Result.Output -join "`n") -notmatch 'ExposureCutSmokeV1 cases=12 failed=0 .* result=pass') {
            throw "$Backend shows wrongly exposed images after a cut."
        }
        # Only a cut waits for the GPU, once. A view that stays black must not wait again.
        $Waits = @([regex]::Matches(($Result.Output -join "`n"), 'SceneExposureCutV1 cut=(\d+)') | ForEach-Object { $_.Groups[1].Value })
        if ($Waits.Count -eq 0 -or ($Waits | Select-Object -Unique).Count -ne $Waits.Count) {
            throw "$Backend waited for the GPU in a frame that was not a cut."
        }
    }

    $Project = Join-Path $Projects "settings/New.spiralproject"
    $Result = Invoke-BoundedProcess -FilePath $Editor -Arguments @("--headless", "--editor-history-smoke", "--show-project-settings", "--project=$Project") -Label "Exposure settings menu" -TimeoutSeconds $ChildTimeoutSeconds
    if ($Result.TimedOut -or $Result.ExitCode -ne 0 -or ($Result.Output -join "`n") -notmatch 'ExposureSettingsUiV1 fields=5 mode=pass undoRedo=pass saveReload=pass result=pass') {
        throw "The automatic exposure fields of Project Settings do not work."
    }

    $script:Request = 0
    function Start-ControlSession([string]$Name) {
        $script:ControlDirectory = Join-Path $Control $Name
        New-Item -ItemType Directory -Force $Control | Out-Null
        $Process = Start-Process $Editor -ArgumentList @("--headless", "`"--project=$Project`"", "`"--editor-control-dir=$script:ControlDirectory`"") -WorkingDirectory $Root -WindowStyle Hidden -PassThru -RedirectStandardOutput "$Control/$Name.log" -RedirectStandardError "$Control/$Name.err"
        $Deadline = (Get-Date).AddSeconds($ChildTimeoutSeconds)
        while (!(Test-Path (Join-Path $script:ControlDirectory "session.info"))) {
            if ($Process.HasExited -or (Get-Date) -gt $Deadline) {
                if (!$Process.HasExited) { $Process.Kill() }
                throw "The Editor did not open its control directory: $(Get-Content "$Control/$Name.log" -Tail 5)"
            }
            Start-Sleep -Milliseconds 100
        }
        return $Process
    }
    function Invoke-Control([string[]]$Command, [int]$ExpectedExit = 0) {
        ++$script:Request
        $Text = & python (Join-Path $PSScriptRoot "EditorMaterialControl.py") --control-dir $script:ControlDirectory --expected-project $Project --request-id "exposure-$script:Request" --timeout-seconds 120 @Command 2>&1
        if ($LASTEXITCODE -ne $ExpectedExit) { throw "$($Command[0]) returned $LASTEXITCODE, expected ${ExpectedExit}: $Text" }
        if ($ExpectedExit -eq 0) { return ($Text | Out-String | ConvertFrom-Json) }
    }
    $Scene = Get-ChildItem (Split-Path $Project) -Recurse -Filter *.spiral | Select-Object -First 1
    $Entity = [regex]::Match([System.IO.File]::ReadAllText($Scene.FullName), '(?m)^Entity (\d+) "?([^"\r\n]+)"?')
    function Assert-Color([object[]]$Expected, [string]$When) {
        $Actual = (Invoke-Control @("inspect-entity", "--entity-id", $Entity.Groups[1].Value, "--expected-name", $Entity.Groups[2].Value)).beforeColorPipeline
        if (($Actual -join " ") -ne ($Expected -join " ")) { throw "Color pipeline ${When}: $Actual, expected $Expected" }
    }
    function Invoke-History([string]$Command) {
        $Revision = (Invoke-Control @("inspect-history")).history.revisionBefore
        [void](Invoke-Control @($Command, "--expected-history-revision", "$Revision"))
    }

    # The values typed into the menu above, then others.
    $Session = Start-ControlSession "first"
    $Typed = @(13, 1, 1, "Automatic", 1, 1, 100, -1.25, -3.5, 14.25, 4.5, 0.75)
    $Sent = @(13, 1, 1, "Automatic", 1, 1, 100, 0.25, -2.5, 15.5, 2.25, 0.5)
    Assert-Color $Typed "after the menu saved it"
    $Set = { param($From, $To) @("set-project-color-pipeline", "--expected-color-pipeline") + @($From | ForEach-Object { "$_" }) + @("--new-color-pipeline") + @($To | ForEach-Object { "$_" }) }
    [void](Invoke-Control (& $Set $Typed $Sent))
    Assert-Color $Sent "after the command"
    [void](Invoke-Control (& $Set $Typed $Sent) 2)
    [void](Invoke-Control (& $Set $Sent @(13, 1, 1, "Automatic", 1, 1, 100, 0.25, 9, 3, 2.25, 0.5)) 1)
    Assert-Color $Sent "after a stale and an invalid command"
    Invoke-History "undo-history"
    Assert-Color $Typed "after undo"
    Invoke-History "redo-history"
    Assert-Color $Sent "after redo"
    # The five defaults have a short form.
    [void](Invoke-Control (& $Set $Sent $Sent[0..6]))
    Assert-Color $Sent[0..6] "with the default automatic exposure"
    [void](Invoke-Control (& $Set $Sent[0..6] $Sent))
    [void](Invoke-Control @("save-project-state"))
    $Session.Kill()
    $Session.WaitForExit()
    $Session = Start-ControlSession "second"
    Assert-Color $Sent "in a second session"
    Write-Host "ExposureControlV1 set=pass stale=rejected invalid=rejected undoRedo=pass shortForm=pass saveReopen=pass result=pass"
} finally {
    if ($Session -and !$Session.HasExited) {
        $Session.Kill()
        $Session.WaitForExit()
    }
    [Environment]::CurrentDirectory = $PreviousDirectory
}
Write-Host "Automatic exposure tests passed."
} finally { Restore-EditorState $EditorStateRoot }
