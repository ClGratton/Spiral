# Save Project As leaves nothing behind: runs the headless Fab import script, keeps its
# imported project and lets the Editor copy it, rename the original away and use the copy.
param(
    [string]$Editor = "",
    [string]$Bash = "$env:ProgramFiles/Git/bin/bash.exe",
    [string]$OutputDirectory = "output/save-as",
    [ValidateRange(60, 3600)]
    [int]$TimeoutSeconds = 900,
    # Run before each Editor with a window; exit code 0 means the GPU is free.
    [string]$GpuWait = ""
)

$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "IsolatedEditorState.ps1")
$EditorStateRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
Save-EditorState $EditorStateRoot
try {
$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
. (Join-Path $PSScriptRoot "InvokeBoundedProcess.ps1")
if (!$Editor) { $Editor = Join-Path $Root "bin/Debug-windows-x86_64/Editor/Editor.exe" }
$Output = Join-Path $Root $OutputDirectory
New-Item -ItemType Directory -Force $Output | Out-Null

$SavedLocalAppData = $env:LOCALAPPDATA
$SavedKeep = $env:SPIRAL_KEEP_SMOKE_ARTIFACTS
$SmokeRoot = $null
$Started = [System.Collections.Generic.List[object]]::new()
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

    # What happens to the copy when the Editor is killed, shares the destination with a second
    # one, or is minimised. Every folder here is below $Work.
    Copy-Item -Recurse (Join-Path $SmokeRoot "uiproject") (Join-Path $Work "Project")
    Add-Type -Namespace SaveAsTest -Name Window -MemberDefinition @'
[DllImport("user32.dll")] public static extern bool ShowWindowAsync(System.IntPtr window, int command);
[DllImport("user32.dll")] public static extern bool PostMessage(System.IntPtr window, uint message, System.IntPtr w, System.IntPtr l);
[DllImport("user32.dll")] public static extern bool IsIconic(System.IntPtr window);
'@
    function Start-Editor([string]$Name, [string]$Mode, [switch]$Window) {
        $Arguments = @("--project=`"$(Join-Path $Work 'Project/ui.spiralproject')`"",
            "`"--editor-recovery-root=$(Join-Path $Work 'Recovery')`"", "`"--editor-recovery-test=$Mode`"")
        # The name makes it an automated run, whose window never takes focus.
        $Arguments += if ($Window) { "--save-as-window-smoke" } else { "--headless" }
        $Log = Join-Path $Output "$Name.log"
        $Process = Start-Process -FilePath $Editor -ArgumentList $Arguments -PassThru -NoNewWindow `
            -RedirectStandardOutput $Log -RedirectStandardError "$Log.err"
        $null = $Process.Handle # keeps the exit code readable
        $Started.Add($Process)
        return @{ Process = $Process; Log = $Log; Name = $Name }
    }
    function Wait-Line($Run, [string]$Pattern) {
        $Deadline = (Get-Date).AddSeconds(180)
        while (!(Select-String -Path $Run.Log -Pattern $Pattern -Quiet)) {
            if ($Run.Process.HasExited -or (Get-Date) -gt $Deadline) { throw "$($Run.Name): no '$Pattern'; see $($Run.Log)" }
            Start-Sleep -Milliseconds 100
        }
    }
    function Wait-Exit($Run) {
        if (!$Run.Process.WaitForExit(180000)) { throw "$($Run.Name) did not close; see $($Run.Log)" }
        if ($Run.Process.ExitCode -ne 0) { throw "$($Run.Name) ended with $($Run.Process.ExitCode); see $($Run.Log)" }
    }
    function Get-Partial([string]$Location) { @(Get-ChildItem $Location -Force -Directory -Filter ".Copy.saving-*") }
    function Assert-That([bool]$Condition, [string]$What) { if (!$Condition) { throw "Save As test failed: $What" } }

    $Location = New-Item -ItemType Directory (Join-Path $Work "Killed")
    $NotOurs = New-Item -ItemType Directory (Join-Path $Location ".Copy.saving-1")
    foreach ($Next in "sweep", "once") {
        $Holder = Start-Editor "holder-$Next" "saveas-hold:$Location"
        Wait-Line $Holder "saveas-hold holding"
        $Mine = @(Get-Partial $Location | Where-Object Name -ne ".Copy.saving-1")
        Assert-That ($Mine.Count -eq 1) "no copy is under way"
        if ($Next -eq "once") {
            # A second Editor copying to the same place leaves the first one's folder alone.
            $Second = Start-Editor "second" "saveas-once:$Location"
            Wait-Line $Second "saveas-once result=pass"; Wait-Exit $Second
            Assert-That (Test-Path $Mine[0].FullName) "the second Editor removed a running Editor's copy"
        }
        Stop-Process -Id $Holder.Process.Id -Force; $Holder.Process.WaitForExit()
        Assert-That (Test-Path $Mine[0].FullName) "the killed Editor left no copy to remove"
        $Mode = if ($Next -eq "once") { "saveas-once:$Location" } else { "saveas-sweep" }
        $After = Start-Editor "after-$Next" $Mode
        Wait-Line $After "result=pass"; Wait-Exit $After
        Assert-That (!(Test-Path $Mine[0].FullName)) "the next $Next kept the abandoned copy"
        Assert-That (Test-Path $NotOurs) "a folder the engine did not write down was removed"
    }
    Write-Host "Save As kill and second Editor test passed"

    function Start-Minimized([string]$Name, [string]$Mode, [string]$Location) {
        if ($GpuWait) { do { pwsh -NoProfile -File $GpuWait -Minutes 5 | Out-Host } while ($LASTEXITCODE -ne 0) }
        $Run = Start-Editor $Name "${Mode}:$Location" -Window
        Wait-Line $Run "$Mode holding"
        $Run.Process.Refresh()
        $Run.Window = $Run.Process.MainWindowHandle
        Assert-That ($Run.Window -ne 0) "$Name has no window"
        [void][SaveAsTest.Window]::ShowWindowAsync($Run.Window, 7) # minimised, not activated
        Start-Sleep -Seconds 2
        Assert-That ([SaveAsTest.Window]::IsIconic($Run.Window)) "$Name was not minimised"
        return $Run
    }
    $Location = New-Item -ItemType Directory (Join-Path $Work "Finished")
    $Run = Start-Minimized "minimized" "saveas-window" $Location
    New-Item -ItemType File (Join-Path $Location "release") | Out-Null
    Wait-Line $Run "Project saved as:"
    Assert-That ([SaveAsTest.Window]::IsIconic($Run.Window) -and !(Get-Partial $Location) `
        -and (Test-Path (Join-Path $Location "Copy/Copy.spiralproject"))) "the minimised copy is not complete"
    [void][SaveAsTest.Window]::PostMessage($Run.Window, 0x10, 0, 0)
    Wait-Exit $Run

    $Location = New-Item -ItemType Directory (Join-Path $Work "Closed")
    $Run = Start-Minimized "minimized-close" "saveas-window" $Location
    [void][SaveAsTest.Window]::PostMessage($Run.Window, 0x10, 0, 0)
    Wait-Exit $Run
    Assert-That (!(Get-ChildItem $Location -Force)) "closing the minimised window left something behind"

    $Location = New-Item -ItemType Directory (Join-Path $Work "Unsaved")
    $Run = Start-Minimized "minimized-unsaved" "saveas-unsaved" $Location
    [void][SaveAsTest.Window]::PostMessage($Run.Window, 0x10, 0, 0)
    Wait-Line $Run "Save As cancelled"
    Start-Sleep -Seconds 2
    Assert-That (!$Run.Process.HasExited -and ![SaveAsTest.Window]::IsIconic($Run.Window) -and !(Get-ChildItem $Location -Force)) `
        "closing with unsaved changes did not ask"
    Stop-Process -Id $Run.Process.Id -Force; $Run.Process.WaitForExit()
    Write-Host "Save As minimised window test passed"
} finally {
    foreach ($Process in $Started) { if (!$Process.HasExited) { Stop-Process -Id $Process.Id -Force; $Process.WaitForExit() } }
    $env:LOCALAPPDATA = $SavedLocalAppData
    $env:SPIRAL_KEEP_SMOKE_ARTIFACTS = $SavedKeep
    Pop-Location
    foreach ($Folder in @($Work, $SmokeRoot)) {
        if ($Folder -and (Test-Path $Folder)) { Remove-Item -LiteralPath $Folder -Recurse -Force }
    }
}
} finally { Restore-EditorState $EditorStateRoot }
