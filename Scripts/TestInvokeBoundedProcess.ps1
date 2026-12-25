param()

$ErrorActionPreference = "Stop"

. (Join-Path $PSScriptRoot "InvokeBoundedProcess.ps1")

$PowerShell = (Get-Process -Id $PID).Path
$Successful = Invoke-BoundedProcess -FilePath $PowerShell -Arguments @("-NoProfile", "-Command", "Write-Output 'bounded stdout'; [Console]::Error.WriteLine('bounded stderr'); exit 0") -Label "bounded-process-self-test-success" -TimeoutSeconds 10
if ($Successful.TimedOut -or $Successful.ExitCode -ne 0 -or
    $Successful.Output -notcontains "bounded stdout" -or $Successful.Output -notcontains "bounded stderr") {
    throw "Bounded-process success self-test did not preserve output or exit code."
}

# cmd prints before the limit even on a busy computer, where a second PowerShell may still be starting.
$Seen = [System.Collections.Generic.List[string]]::new()
$TimedOut = Invoke-BoundedProcess -FilePath $env:ComSpec -Arguments @("/c", "echo child-started& ping -n 300 127.0.0.1 >nul") -Label "bounded-process-self-test-timeout" -TimeoutSeconds 5 -OnLine { param($Line, $Child) $Seen.Add("$($Child.Id) $Line") }
if (!$TimedOut.TimedOut) {
    throw "Bounded-process timeout self-test did not time out."
}
if (!($TimedOut.Output -match '^child-started') -or $Seen.Count -ne 1 -or $Seen[0] -ne "$($TimedOut.ProcessId) child-started") {
    throw "Bounded-process timeout self-test did not capture the child-process diagnostic output."
}

Write-Host "Bounded process self-test passed: output/exit propagation and timeout tree termination."
