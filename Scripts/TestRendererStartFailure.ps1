# Breaks every step of the renderer start on purpose and proves how the engine ends:
# exit code 1, the reason as the last line, no crash report. A real crash is still
# reported, with the names of its functions. The Sandbox can run without a device, so
# there a missing D3D12 device falls back and the log names the backend that runs.
param(
    [ValidateSet("Debug", "Release", "Dist")]
    [string]$Configuration = "Debug",

    [ValidateSet("D3D12", "Vulkan")]
    [string[]]$Backend = @("D3D12", "Vulkan"),

    [string]$Action = "vs2022",

    [ValidateRange(1, 3600)]
    [int]$ChildTimeoutSeconds = 180
)

$ErrorActionPreference = "Stop"
$Root = Resolve-Path (Join-Path $PSScriptRoot "..")
. (Join-Path $PSScriptRoot "InvokeBoundedProcess.ps1")
. (Join-Path $PSScriptRoot "IsolatedEditorState.ps1")

$Bin = Join-Path $Root "bin/$Configuration-windows-x86_64$(if ($Action -like "gmake*") { "-$Action" })"
$CrashDirectory = Join-Path $Root "output/crashes"
$LogDirectory = Join-Path $Root "output/logs"
[void](New-Item -ItemType Directory -Force $LogDirectory)
$CheckFlags = @("--rhi-sampled-table-smoke", "--render-graph-execution-smoke")
# Leaves the Scene renderer alive, which must go before its device.
$VulkanCheckFlags = @("--vulkan-scene-viewport-raster-smoke")
$NoAdapter = "No Such Adapter"

$Cases = @(
    @{ Name = "device"; Arguments = @("--renderer-fail-at=device"); Reason = "failed on purpose at: device" },
    @{ Name = "adapter"; Arguments = @("--renderer-adapter=$NoAdapter", "--renderer-adapter-strict"); Reason = $NoAdapter },
    @{ Name = "adapter-name"; Arguments = @("--renderer-adapter-strict"); Reason = "requires --renderer-adapter=" },
    @{ Name = "check"; Arguments = $CheckFlags + "--renderer-fail-at=check"; Reason = "failed on purpose at: check" },
    @{ Name = "presentation"; Arguments = @("--renderer-fail-at=presentation"); Reason = "failed on purpose at: presentation" },
    @{ Name = "check-while-running"; Arguments = @("--smooth-frametime-candidate-smoke", "--smooth-frametime-candidate=none"); Reason = "candidate smoke selector is invalid" },
    @{ Name = "crash"; Arguments = @("--renderer-fail-at=crash"); Reason = "Fatal signal. Crash report: "; Crash = $true }
)

function Get-CrashReport { Get-ChildItem $CrashDirectory -Filter *.txt -ErrorAction SilentlyContinue | ForEach-Object FullName }

$Failures = [System.Collections.Generic.List[string]]::new()
Save-EditorState $Root
try {
    foreach ($Name in $Backend) {
        foreach ($Program in @("Editor", "Sandbox")) {
            foreach ($Case in $Cases) {
                # Only the Editor has a presentation.
                if ($Case.Name -eq "presentation" -and $Program -eq "Sandbox") { continue }
                $FallsBack = $Case.Name -eq "device" -and $Program -eq "Sandbox" -and $Name -eq "D3D12"
                $Label = "$Name $Program start failure: $($Case.Name)"
                $Log = Join-Path $LogDirectory "start-failure-$Name-$Program-$($Case.Name).log"
                if (Test-Path $Log) { Remove-Item -LiteralPath $Log }
                $Arguments = @("--smoke-test") + $(if ($Name -eq "Vulkan") { "--renderer-vulkan" }) + $Case.Arguments
                if ($Name -eq "Vulkan" -and $Case.Name -eq "check") { $Arguments += $VulkanCheckFlags }
                # One file for both streams keeps the order a terminal shows. The command goes
                # through the environment because cmd does not read escaped quotes.
                $Quoted = @(Join-Path $Bin "$Program/$Program.exe") + @($Arguments | Where-Object { $_ }) | ForEach-Object { '"' + $_ + '"' }
                $env:SPIRAL_START_COMMAND = ($Quoted -join ' ') + ' > "' + $Log + '" 2>&1'
                $ReportsBefore = @(Get-CrashReport)
                $Result = Invoke-BoundedProcess -FilePath $env:ComSpec -Arguments @("/d", "/c", "%SPIRAL_START_COMMAND%") -Label $Label -TimeoutSeconds $ChildTimeoutSeconds
                $NewReports = @(Get-CrashReport | Where-Object { $_ -notin $ReportsBefore })
                $Lines = @(Get-Content $Log)
                $Last = [string]$Lines[-1]
                $ExpectedExit = if ($Case["Crash"]) { 139 } elseif ($FallsBack) { 0 } else { 1 }
                $ExpectedReports = if ($Case["Crash"]) { 1 } else { 0 }
                $Reason = if ($FallsBack) { "[Engine] Log shutdown" } else { $Case.Reason }
                $Problem = if ($Result.TimedOut) { "timed out" }
                    elseif ($Result.ExitCode -ne $ExpectedExit) { "exit code $($Result.ExitCode), expected $ExpectedExit" }
                    elseif (!$Last.Contains($Reason)) { "last line does not hold '$Reason'" }
                    elseif ($NewReports.Count -ne $ExpectedReports) { "$($NewReports.Count) crash reports, expected $ExpectedReports" }
                    elseif ($FallsBack -and $Lines -notcontains "[Info] Renderer initialized with backend: NVRHI Common") { "the fallback backend is not reported" }
                    elseif ($Case["Crash"] -and $Action -like "vs*" -and (Get-Content -Raw $NewReports[0]) -notmatch "NVRHIRenderBackend::InitializeDevice") { "the crash report does not name the function" }
                Write-Host "RendererStartFailureV1 backend=$Name program=$Program case=$($Case.Name) exit=$($Result.ExitCode) crashReports=$($NewReports.Count) result=$(if ($Problem) { "fail ($Problem)" } else { 'pass' }) last=$Last"
                if ($Problem) { $Failures.Add("$Label $Problem") }
            }
        }
    }
} finally {
    Remove-Item Env:SPIRAL_START_COMMAND -ErrorAction SilentlyContinue
    Restore-EditorState $Root
}
if ($Failures.Count) { throw "Renderer start failures did not end cleanly:`n$($Failures -join "`n")" }
Write-Host "Renderer start failure test passed"
