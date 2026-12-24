# Kills a background Editor while it edits and checks what the next start brings back: the
# last few seconds at most, whole, unsaved until saved, and never by changing the project.
# The last case turns the recovery copy off, and must lose the work.
param(
    [string]$Editor = "",
    [string]$OutputDirectory = "output/recovery",
    [int]$LargeEntityCount = 10000,
    [int]$IntervalSeconds = 5
)

$ErrorActionPreference = "Stop"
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
$SavedSettings = if (Test-Path $Settings) { [System.IO.File]::ReadAllBytes($Settings) } else { $null }
$Results = [System.Collections.Generic.List[string]]::new()

function Invoke-Editor([string]$Name, [string[]]$Arguments, [scriptblock]$KillOnLine) {
    # One graphics process at a time on this computer.
    while (Get-Process Editor -ErrorAction SilentlyContinue) { Start-Sleep -Milliseconds 500 }
    $Run = Invoke-BoundedProcess -FilePath $Editor -Label $Name -TimeoutSeconds 180 -OnLine $KillOnLine `
        -Arguments (@("--project=$Project", "--editor-recovery-root=$(Join-Path $Work 'Copies')") + $Arguments) 6>$null
    $Run.Output | Out-File -Encoding utf8 (Join-Path $Output "$Name.log")
    if ($Run.TimedOut -or ($Run.ExitCode -eq 0) -eq [bool]$KillOnLine) {
        throw "$Name ended with exit code $($Run.ExitCode), timed out: $($Run.TimedOut); see $Output/$Name.log"
    }
    return $Run.Output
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

function Invoke-KilledEdit([string]$Name, [int]$Entities, [int]$Writes = 2) {
    # A new moment each time, so that some runs end in the middle of a write. It is counted in what the
    # Editor has done and in its own time stamps: a busy computer only takes longer to get there.
    $State = @{ First = [long]0; Edits = 0; Writes = 0 }
    $Delay = Get-Random -Minimum ($IntervalSeconds * 1400) -Maximum ($IntervalSeconds * 3400)
    $Lines = Invoke-Editor $Name @("--editor-recovery-test=edit:$Entities") {
        param($Line, $Process)
        if ($Line -match "RecoveryTestV1 write ") { ++$State.Writes }
        elseif ($Line -match "RecoveryTestV1 edit=\d+ unixMs=(\d+)") {
            if (++$State.Edits -eq 1) { $State.First = [long]$Matches[1] }
            if ($State.Edits -gt 10 -and $State.Writes -ge $Writes -and [long]$Matches[1] - $State.First -ge $Delay) {
                Start-Sleep -Milliseconds (Get-Random -Maximum 700)
                Stop-Process -Id $Process.Id -Force -ErrorAction SilentlyContinue
            }
        }
    }
    $Edits = [ordered]@{}
    foreach ($Match in ($Lines | Select-String "RecoveryTestV1 edit=(\d+) unixMs=(\d+)").Matches) {
        $Edits[$Match.Groups[1].Value] = [long]$Match.Groups[2].Value
    }
    Assert-That ($Edits.Count -gt 10) "$Name was killed before it had edited"
    # What this computer needed for a write and for the ten frames between two edits, as the Editor measured it.
    $Number = "=([\d.e+-]+)"
    $Slack = 3000
    foreach ($Match in ($Lines | Select-String "serializeMs$Number diskMs$Number longestFrameWhileWritingMs$Number longestFrameOtherwiseMs$Number").Matches) {
        $Value = @($Match.Groups | Select-Object -Skip 1 | ForEach-Object { [double]$_.Value })
        $Slack = [Math]::Max($Slack, 2 * ($Value[0] + $Value[1]) + 12 * [Math]::Max($Value[2], $Value[3]))
    }
    foreach ($Line in $Lines | Select-String "RecoveryTestV1 write" | Select-Object -Last 2) { $Results.Add("$Name $($Line.Line)") }
    return @{ Edits = $Edits; Last = [long]($Edits.Values | Select-Object -Last 1); Delay = $Delay; Slack = $Slack }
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

        $Lines = Invoke-Editor "$($Case.Name)-accept" @("--editor-recovery-test=accept")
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
        $Results.Add("$($Case.Name) entities=$($Case.Entities) editedForMs=$($Killed.Delay) slackMs=$([int]$Killed.Slack) edits=$($Killed.Edits.Count) recovered=$Counter lostMs=$Lost")
    }

    $Before = Get-ProjectHashes
    Invoke-KilledEdit "decline-killed" 20 | Out-Null
    $Answer = Get-Answer (Invoke-Editor "decline" @("--editor-recovery-test=decline"))
    Assert-That ($Answer[1].Value -eq "declined" -and $Answer[4].Value -eq "no") "declining was not possible"
    $Answer = Get-Answer (Invoke-Editor "decline-after" @("--editor-recovery-test=expect-none"))
    Assert-That ($Answer[1].Value -eq "not-asked" -and (Get-ProjectHashes) -eq $Before) "declining asked again or changed the project"

    # Without the recovery copy the same kill loses the work: the checks above can fail.
    Set-Interval 0
    Invoke-KilledEdit "off-killed" 20 0 | Out-Null
    $Answer = Get-Answer (Invoke-Editor "off-after" @("--editor-recovery-test=accept"))
    Assert-That ($Answer[1].Value -eq "not-asked" -and (Get-ProjectHashes) -eq $Before) "Off still kept a copy"

    $Results | Out-File -Encoding utf8 (Join-Path $Output "results.txt")
    $Results | Write-Host
    Remove-Item -LiteralPath $Work -Recurse -Force
    Write-Host "EditorRecoveryTestV1 killed=5 recovered=3 declined=1 off=lost result=pass"
} finally {
    if ($null -ne $SavedSettings) { [System.IO.File]::WriteAllBytes($Settings, $SavedSettings) }
    elseif (Test-Path $Settings) { Remove-Item -LiteralPath $Settings }
    Pop-Location
}
