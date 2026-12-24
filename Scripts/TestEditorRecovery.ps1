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

function Invoke-Editor([string]$Name, [string[]]$Arguments, [int]$KillAfterMilliseconds = 0) {
    # One graphics process at a time on this computer.
    while (Get-Process Editor -ErrorAction SilentlyContinue) { Start-Sleep -Milliseconds 500 }
    $Killer = $null
    if ($KillAfterMilliseconds) {
        # Only the Editor that this script starts: same program, this process as its parent.
        $Killer = Start-ThreadJob -ArgumentList $Editor, $PID, $KillAfterMilliseconds -ScriptBlock {
            param($Path, $Parent, $Delay)
            do {
                Start-Sleep -Milliseconds 50
                $Target = Get-Process Editor -ErrorAction SilentlyContinue |
                    Where-Object { $_.Path -eq $Path -and $_.Parent.Id -eq $Parent } | Select-Object -First 1
            } until ($Target)
            Start-Sleep -Milliseconds $Delay
            Stop-Process -Id $Target.Id -Force
        }
    }
    try {
        $Run = Invoke-BoundedProcess -FilePath $Editor -Label $Name -TimeoutSeconds 180 `
            -Arguments (@("--project=$Project", "--editor-recovery-root=$(Join-Path $Work 'Copies')") + $Arguments) 6>$null
    } finally {
        if ($Killer) { Remove-Job $Killer -Force }
    }
    $Run.Output | Out-File -Encoding utf8 (Join-Path $Output "$Name.log")
    if ($Run.TimedOut -or ($Run.ExitCode -eq 0) -eq [bool]$KillAfterMilliseconds) {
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

function Invoke-KilledEdit([string]$Name, [int]$Entities) {
    # A new moment each time, so that some runs end in the middle of a write.
    $Delay = Get-Random -Minimum 13000 -Maximum 22000
    while ($true) {
        $Lines = Invoke-Editor $Name @("--editor-recovery-test=edit:$Entities") $Delay
        $Edits = [ordered]@{}
        foreach ($Match in ($Lines | Select-String "RecoveryTestV1 edit=(\d+) unixMs=(\d+)").Matches) {
            $Edits[$Match.Groups[1].Value] = [long]$Match.Groups[2].Value
        }
        # A busy computer edits slowly: the same again from the start, with twice the time.
        if ($Edits.Count -gt 10 -or $Delay -gt 60000) { break }
        $Copies = Join-Path $Work "Copies"
        if (Test-Path $Copies) { Remove-Item -LiteralPath $Copies -Recurse -Force }
        $Delay *= 2
    }
    Assert-That ($Edits.Count -gt 10) "$Name was killed before it had edited"
    foreach ($Line in $Lines | Select-String "RecoveryTestV1 write" | Select-Object -Last 2) { $Results.Add("$Name $($Line.Line)") }
    return @{ Edits = $Edits; Last = [long]($Edits.Values | Select-Object -Last 1); Delay = $Delay }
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
        Assert-That ($Lost -le ($IntervalSeconds * 1000 + 3000)) "$($Case.Name): the last $Lost ms of work were lost"

        # The saved scene, read as text: every entity, and one moment rather than a mix of two.
        $Scene = [System.IO.File]::ReadAllText((Join-Path (Split-Path $Project) "Scenes/Main.spiral"))
        Assert-That ([regex]::Matches($Scene, '(?m)^Entity \d+ "Generated \d+"').Count -eq $Case.Entities) `
            "$($Case.Name): entities are missing"
        # "Transform <entity> <sector xyz> <position xyz> ...": the test moves the counter to its own number.
        Assert-That ($Scene -match "(?m)^Entity (\d+) `"Counter $Counter`"\r?`nTransform \1 0 0 0 $Counter 0 0 ") `
            "$($Case.Name): the counter's name and position differ"
        $Answer = Get-Answer (Invoke-Editor "$($Case.Name)-after-save" @("--editor-recovery-test=expect-none"))
        Assert-That ($Answer[1].Value -eq "not-asked" -and $Answer[2].Value -eq $Counter) "$($Case.Name): asked again after the save"
        $Results.Add("$($Case.Name) entities=$($Case.Entities) killedAfterMs=$($Killed.Delay) edits=$($Killed.Edits.Count) recovered=$Counter lostMs=$Lost")
    }

    $Before = Get-ProjectHashes
    Invoke-KilledEdit "decline-killed" 20 | Out-Null
    $Answer = Get-Answer (Invoke-Editor "decline" @("--editor-recovery-test=decline"))
    Assert-That ($Answer[1].Value -eq "declined" -and $Answer[4].Value -eq "no") "declining was not possible"
    $Answer = Get-Answer (Invoke-Editor "decline-after" @("--editor-recovery-test=expect-none"))
    Assert-That ($Answer[1].Value -eq "not-asked" -and (Get-ProjectHashes) -eq $Before) "declining asked again or changed the project"

    # Without the recovery copy the same kill loses the work: the checks above can fail.
    Set-Interval 0
    Invoke-KilledEdit "off-killed" 20 | Out-Null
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
