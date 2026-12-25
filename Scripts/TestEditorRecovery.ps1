# Kills a background Editor while it edits and checks what the next start brings back: the
# last few seconds at most, whole, unsaved until saved, and never by changing the project.
# The last case turns the recovery copy off, and must lose the work.
param(
    [string]$Editor = "",
    [string]$OutputDirectory = "output/recovery",
    [int]$LargeEntityCount = 10000,
    [int]$IntervalSeconds = 5,
    # Run before each Editor; exit code 0 means the GPU is free.
    [string]$GpuWait = "",
    # Ends an Editor that hangs; a busy computer needs long to start one and to edit.
    [ValidateRange(60, 3600)]
    [int]$TimeoutSeconds = 600
)

$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "IsolatedEditorState.ps1")
$EditorStateRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
Save-EditorState $EditorStateRoot
try {
$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
. (Join-Path $PSScriptRoot "InvokeBoundedProcess.ps1")
if (!$Editor) { $Editor = Join-Path $Root "bin/Debug-windows-x86_64/Editor/Editor.exe" }
if (!(Test-Path $Editor)) { throw "Required program not found: $Editor" }
$Editor = (Resolve-Path $Editor).Path
$Output = Join-Path $Root $OutputDirectory
New-Item -ItemType Directory -Force $Output | Out-Null
$Work = Join-Path $Output "work-$PID"
$Project = Join-Path $Work "Game/Game.spiralproject"
$Settings = Join-Path $Root "output/editor/engine-settings.spiralsettings"
$Results = [System.Collections.Generic.List[string]]::new()

function Invoke-Editor([string]$Name, [string[]]$Arguments) {
    Wait-Gpu
    $Run = Invoke-BoundedProcess -FilePath $Editor -Label $Name -TimeoutSeconds $TimeoutSeconds `
        -Arguments (@("--project=$Project", "--editor-recovery-root=$(Join-Path $Work 'Copies')") + $Arguments) 6>$null
    $Run.Output | Out-File -Encoding utf8 (Join-Path $Output "$Name.log")
    if ($Run.TimedOut -or $Run.ExitCode -ne 0) {
        throw "$Name ended with exit code $($Run.ExitCode), timed out: $($Run.TimedOut); see $Output/$Name.log"
    }
    return $Run.Output
}

# One graphics process at a time on this computer.
function Wait-Gpu {
    if ($GpuWait) { do { pwsh -NoProfile -File $GpuWait -Minutes 5 | Out-Host } while ($LASTEXITCODE -ne 0) }
    while (Get-Process Editor -ErrorAction SilentlyContinue) { Start-Sleep -Milliseconds 500 }
}

function Get-ProjectHashes {
    $Files = Get-ChildItem (Split-Path $Project) -Recurse -File | Sort-Object FullName
    return ($Files | ForEach-Object { "$($_.FullName) $((Get-FileHash $_.FullName).Hash)" }) -join "`n"
}

function Assert-That([bool]$Condition, [string]$What) {
    if (!$Condition) { throw "Recovery test failed: $What; see $Output" }
}

function Get-Answer([string[]]$Lines) {
    $Line = $Lines | Select-String "RecoveryTestV1 answer=(\S+) counter=(\d+) entities=(\d+) unsaved=(\S+)" | Select-Object -Last 1
    Assert-That ([bool]$Line) "the question was not answered"
    return $Line.Matches[0].Groups
}

# What this computer needs beyond the interval before a copy holds an edit: the write itself and the
# ten frames between two edits, as the Editor measured them. Never less than 3 seconds.
function Get-Slack([string]$Log) {
    $Number = "=([\d.e+-]+)"
    $Slack = 3000
    foreach ($Match in Select-String -Path $Log -Pattern "serializeMs$Number diskMs$Number longestFrameWhileWritingMs$Number longestFrameOtherwiseMs$Number" | ForEach-Object Matches) {
        $Value = @($Match.Groups | Select-Object -Skip 1 | ForEach-Object { [double]$_.Value })
        $Slack = [Math]::Max($Slack, 2 * ($Value[0] + $Value[1]) + 12 * [Math]::Max($Value[2], $Value[3]))
    }
    return [int]$Slack
}

# Kills the Editor once it has edited more than ten times and, unless the copy is off, has
# written one. The wait after that is longer than the work that may be lost, so a writer that
# stops after its first copy is noticed, and random, so that some runs end during a write.
function Invoke-KilledEdit([string]$Name, [int]$Entities, [bool]$Copies = $true) {
    Wait-Gpu
    $Log = Join-Path $Output "$Name.log"
    Remove-Item -LiteralPath $Log -ErrorAction Ignore
    $Arguments = @("--project=$Project", "--editor-recovery-root=$(Join-Path $Work 'Copies')",
        "--editor-recovery-test=edit:$Entities") | ForEach-Object { "`"$_`"" }
    $SavedBackground = $env:GE_BACKGROUND_WINDOW
    $env:GE_BACKGROUND_WINDOW = "1" # the window never takes focus
    $Process = $null
    try {
        $Process = Start-Process -FilePath $Editor -ArgumentList $Arguments -PassThru -NoNewWindow `
            -RedirectStandardOutput $Log -RedirectStandardError "$Log.err"
        $Deadline = (Get-Date).AddSeconds($TimeoutSeconds)
        do {
            Start-Sleep -Milliseconds 100
            Assert-That (!$Process.HasExited -and (Get-Date) -lt $Deadline) "$Name ended or stalled before it had edited"
        } until (@(Select-String -Path $Log -Pattern "RecoveryTestV1 edit=").Count -gt 10 `
                -and (!$Copies -or (Select-String -Path $Log -Pattern "RecoveryTestV1 write" -Quiet)))
        $Delay = $IntervalSeconds * 1000 + (Get-Slack $Log) + 1000 + (Get-Random -Maximum ($IntervalSeconds * 1000))
        Start-Sleep -Milliseconds $Delay
        Assert-That (!$Process.HasExited) "$Name ended by itself"
        Stop-Process -Id $Process.Id -Force
        $Process.WaitForExit()
    } finally {
        if ($Process -and !$Process.HasExited) { Stop-Process -Id $Process.Id -Force; $Process.WaitForExit() }
        $env:GE_BACKGROUND_WINDOW = $SavedBackground
    }
    $Lines = @(Get-Content -LiteralPath $Log)
    $Edits = [ordered]@{}
    foreach ($Match in ($Lines | Select-String "RecoveryTestV1 edit=(\d+) unixMs=(\d{13})").Matches) {
        $Edits[$Match.Groups[1].Value] = [long]$Match.Groups[2].Value
    }
    foreach ($Line in $Lines | Select-String "RecoveryTestV1 write" | Select-Object -Last 2) { $Results.Add("$Name $($Line.Line)") }
    return @{ Edits = $Edits; Last = [long]($Edits.Values | Select-Object -Last 1); Delay = $Delay; Slack = Get-Slack $Log }
}

Push-Location $Root
try {
    New-Item -ItemType Directory -Force (Split-Path $Settings), (Split-Path $Project) | Out-Null
    function Set-Interval([int]$Seconds) {
        [System.IO.File]::WriteAllText($Settings,
            "SpiralEditorSettings 3`nViewportNavigationPreset Fusion`nFabBrowser Disabled`nRecoveryCopySeconds $Seconds`n")
    }
    Set-Interval $IntervalSeconds
    Invoke-Editor "create" @("--headless", "--smoke-test", "--project-save-smoke") | Out-Null
    Assert-That (Test-Path $Project) "the fixture project was not created"
    $Pristine = Join-Path $Work "Pristine"
    Copy-Item (Split-Path $Project) $Pristine -Recurse

    foreach ($Case in @(@{ Name = "small"; Entities = 20 }, @{ Name = "large-1"; Entities = $LargeEntityCount },
            @{ Name = "large-2"; Entities = $LargeEntityCount })) {
        Remove-Item (Split-Path $Project) -Recurse -Force
        Copy-Item $Pristine (Split-Path $Project) -Recurse
        $Before = Get-ProjectHashes
        $Killed = Invoke-KilledEdit "$($Case.Name)-killed" $Case.Entities
        Assert-That ((Get-ProjectHashes) -eq $Before) "$($Case.Name): the project's files changed without a save"

        # The small case comes back on the other graphics API, because the first one cannot start.
        $Fallback = if ($Case.Name -eq "small") { @("--renderer-fallback-smoke=D3D12", "--renderer-fail-at=device@D3D12") } else { @() }
        $Lines = Invoke-Editor "$($Case.Name)-accept" (@("--editor-recovery-test=accept") + $Fallback)
        Assert-That (!$Fallback -or [bool]($Lines -match "RendererStartFallbackNoticeV1 state=shown failed=Direct3D 12 running=Vulkan")) `
            "$($Case.Name): the Editor did not start on the other graphics API"
        $Answer = Get-Answer $Lines
        $Counter = $Answer[2].Value
        Assert-That ($Answer[1].Value -eq "accepted" -and [bool]($Lines -match "RecoveryTestV1 beforeSave=unsaved closed=yes")) `
            "$($Case.Name): the copy was not offered, or the recovered work was not marked unsaved"
        Assert-That ($Killed.Edits.Contains($Counter)) "$($Case.Name): recovered edit $Counter was never made"
        $Lost = $Killed.Last - $Killed.Edits[$Counter]
        Assert-That ($Lost -le ($IntervalSeconds * 1000 + $Killed.Slack)) "$($Case.Name): the last $Lost ms of work were lost"

        # The saved scene, read as text: every entity, and one moment rather than a mix of two.
        $Scene = [System.IO.File]::ReadAllText((Join-Path (Split-Path $Project) "Scenes/Main.spiral"))
        Assert-That ([regex]::Matches($Scene, '(?m)^Entity \d+ "Generated \d+"').Count -eq $Case.Entities) `
            "$($Case.Name): entities are missing"
        # "Transform <entity> <sector xyz> <position xyz> ...": the test moves the counter to its own number.
        Assert-That ($Scene -match "(?m)^Entity (\d+) `"Counter $Counter`"\r?`nTransform \1 0 0 0 $Counter 0 0 ") `
            "$($Case.Name): the counter's name and position differ"
        $Answer = Get-Answer (Invoke-Editor "$($Case.Name)-after-save" @("--editor-recovery-test=expect-none"))
        Assert-That ($Answer[1].Value -eq "not-asked" -and $Answer[2].Value -eq $Counter) "$($Case.Name): asked again after the save"
        $Results.Add("$($Case.Name) entities=$($Case.Entities) killedMsAfterReady=$($Killed.Delay) slackMs=$($Killed.Slack) edits=$($Killed.Edits.Count) recovered=$Counter lostMs=$Lost")
    }

    $Before = Get-ProjectHashes
    Invoke-KilledEdit "decline-killed" 20 | Out-Null
    $Answer = Get-Answer (Invoke-Editor "decline" @("--editor-recovery-test=decline"))
    Assert-That ($Answer[1].Value -eq "declined" -and $Answer[4].Value -eq "no") "declining was not possible"
    $Answer = Get-Answer (Invoke-Editor "decline-after" @("--editor-recovery-test=expect-none"))
    Assert-That ($Answer[1].Value -eq "not-asked" -and (Get-ProjectHashes) -eq $Before) "declining asked again or changed the project"

    # Without the recovery copy the same kill loses the work: the checks above can fail.
    Set-Interval 0
    Invoke-KilledEdit "off-killed" 20 $false | Out-Null
    $Answer = Get-Answer (Invoke-Editor "off-after" @("--editor-recovery-test=accept"))
    Assert-That ($Answer[1].Value -eq "not-asked" -and (Get-ProjectHashes) -eq $Before) "Off still kept a copy"

    $Results | Out-File -Encoding utf8 (Join-Path $Output "results.txt")
    $Results | Write-Host
    Remove-Item -LiteralPath $Work -Recurse -Force
    Write-Host "EditorRecoveryTestV1 killed=5 recovered=3 declined=1 off=lost result=pass"
} finally {
    Pop-Location
}
} finally { Restore-EditorState $EditorStateRoot }
