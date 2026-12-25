# Breaks every step of the renderer start on purpose and proves how the engine ends:
# exit code 1, the reason as the last line, no crash report. A real crash is still
# reported, with the names of its functions. No run of a script changes its API by itself.
# --renderer-fallback-smoke=<API> then takes the place of a person whose first API is the
# given one: the other API must take over once, with nothing left of the first, and when
# both fail the person must get the message window. Its text and the decision to show it
# are logged by the smoke, which opens none. The last case starts each program as a person
# does, on a desktop of its own that nobody sees, and reads the real window there.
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
. (Join-Path $PSScriptRoot "VulkanValidation.ps1")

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

$ApiNames = @{ D3D12 = "Direct3D 12"; Vulkan = "Vulkan" }
$ApiFlags = @{ D3D12 = "--renderer-d3d12"; Vulkan = "--renderer-vulkan" }
$Capture = Join-Path $Root "output/captures/editor-viewport.bmp"
$Project = Join-Path $Root "output/projects/StartFallback/StartFallback.spiralproject"
$DamagedProject = Join-Path $Root "output/projects/Damaged/Damaged.spiralproject"

# The cases of a person's launch. Tries: how many APIs start. Runs: the one that is left.
function Get-PersonCase([string]$First, [string]$Program) {
    $Other = if ($First -eq "D3D12") { "Vulkan" } else { "D3D12" }
    $Smoke = "--renderer-fallback-smoke=$First"
    $Steps = if ($Program -eq "Editor") { @("device", "check", "presentation") } else { @("device", "check") }
    foreach ($Step in $Steps) {
        @{ Name = "fallback-$Step"; Arguments = @($Smoke, "--renderer-fail-at=$Step@$First"); Runs = $Other; Step = $Step }
        @{ Name = "nothing-starts-$Step"; Arguments = @($Smoke, "--renderer-fail-at=$Step"); Tries = 2; Step = $Step
            Reason = "$($ApiNames[$First]) could not start: Renderer start failed on purpose at: $Step. $($ApiNames[$Other]) could not start: Renderer start failed on purpose at: $Step" }
        @{ Name = "named-$Step"; Arguments = @($Smoke, $ApiFlags[$First], "--renderer-fail-at=$Step"); Tries = 1; Step = $Step
            Reason = "Stopped: Renderer start failed on purpose at: $Step" }
    }
    # A step that throws: the reason of the first API must not get lost here either.
    @{ Name = "nothing-starts-throw"; Arguments = @($Smoke, "--renderer-fail-at=throw-check"); Tries = 2; Step = "check"
        Reason = "$($ApiNames[$First]) could not start: Renderer start failed on purpose at: check. $($ApiNames[$Other]) could not start: Renderer start failed on purpose at: check" }
    if ($Program -ne "Editor") { return }
    @{ Name = "nothing-starts-throw-presentation"; Arguments = @($Smoke, "--renderer-fail-at=throw-presentation"); Tries = 2; Step = "presentation"
        Reason = "$($ApiNames[$First]) could not start: Renderer start failed on purpose at: presentation. $($ApiNames[$Other]) could not start: Renderer start failed on purpose at: presentation" }
    # The first API ran up to its presentation, so it had given its name to the crash report.
    @{ Name = "second-start-crash"; Arguments = @($Smoke, "--renderer-fail-at=presentation@$First,crash@$Other"); Tries = 2; Step = "presentation"
        Reason = "Fatal signal. Crash report: "; Crash = $true; ReportHolds = "Application: Spiral Editor\s*\n" }
    if ($First -eq "Vulkan") {
        # Not on purpose: the loader really finds no driver.
        @{ Name = "fallback-no-driver"; Arguments = @($Smoke); Runs = $Other; Why = "No installed Vulkan driver can draw into a window"; NoVulkanDriver = $true }
    }
    # The API had started, so what the project lacks is no reason to try the other one.
    @{ Name = "damaged-project"; Arguments = @($Smoke, "--project=$DamagedProject"); Tries = 1; Step = "project"; Reason = "Stopped: could not open the --project manifest" }
    @{ Name = "nothing-starts-mixed"; Arguments = @($Smoke, "--renderer-fail-at=device@$First,presentation@$Other"); Tries = 2; Step = "device"
        Reason = "$($ApiNames[$Other]) could not start: Renderer start failed on purpose at: presentation" }
    @{ Name = "fallback-draws"; Arguments = @($Smoke, "--renderer-fail-at=device@$First", "--capture-viewport", "--capture-viewport-frame=20", "--project=$Project"); Runs = $Other; Step = "device"; Draws = $true }
    @{ Name = "fallback-crash"; Arguments = @($Smoke, "--renderer-fail-at=device@$First,presentation-crash@$Other"); Tries = 2; Step = "device"
        Reason = "Fatal signal. Crash report: "; Crash = $true; ReportHolds = "Application: Spiral Editor \(NVRHI $Other\)" }
}

# What is wrong with the log of a person's launch, or nothing.
function Get-PersonProblem($Case, [string]$First, [string]$Program, [string[]]$Lines) {
    $Other = if ($First -eq "D3D12") { "Vulkan" } else { "D3D12" }
    $Why = if ($Case["Why"]) { $Case.Why } else { "Renderer start failed on purpose at: $($Case.Step)" }
    $Trying = "$($ApiNames[$First]) could not start, trying $($ApiNames[$Other]) once. Reason: $Why"
    $Tries = if ($Case["Runs"]) { 2 } else { $Case.Tries }
    if (@($Lines -match "could not start, trying").Count -ne $Tries - 1) { return "the number of fallbacks is not $($Tries - 1)" }
    if ($Tries -eq 2 -and !($Lines -match [regex]::Escape($Trying))) { return "the fallback line does not say what failed and why" }
    $Windows = @(0..($Lines.Count - 1) | Where-Object { $Lines[$_] -match "Created GLFW window" })
    if ($Windows.Count -ne $Tries) { return "$($Windows.Count) windows, expected one for each API" }
    $Released = @($Lines -match "D3D12 device released: remainingReferences=")
    if (!$Case["Crash"] -and ($Released.Count -ne [int]($Tries -eq 2 -or $First -eq "D3D12") -or $Released -notmatch "=0$")) { return "D3D12 objects are left: $Released" }
    if ($Tries -eq 2 -and $First -eq "D3D12" -and [array]::FindIndex($Lines, [Predicate[string]] { $args[0] -match "D3D12 device released" }) -gt $Windows[1]) { return "the second start began before the first one was gone" }
    $Message = @($Lines -match "FailureMessageV1 decision=show")
    if (!$Case["Runs"]) {
        if ($Case["Crash"]) { return }
        $Expected = "text=Spiral $Program could not start.||" + ($Lines[-1] -replace "^.*Stopped: ")
        if ($Message.Count -ne 1 -or !$Message[0].EndsWith($Expected)) { return "the person does not get the message window with '$Expected'" }
        return
    }
    if ($Message.Count) { return "the message window opens although the program runs" }
    if (@($Lines -match "Renderer initialized with backend: ")[-1] -notmatch "NVRHI $Other$") { return "the log does not name the backend that runs" }
    if ($Program -eq "Sandbox") {
        if (!($Lines -match "Window title: Spiral Sandbox - running on $($ApiNames[$Other]): $($ApiNames[$First]) could not start")) { return "the window title does not say it" }
        return
    }
    $Shown = @($Lines -match "RendererStartFallbackNoticeV1 state=shown failed=$($ApiNames[$First]) running=$($ApiNames[$Other]) active=NVRHI $Other reason=$Why")
    $Closed = @($Lines -match "RendererStartFallbackNoticeV1 state=closed")
    if ($Shown.Count -ne 1) { return "the notice is not shown" }
    if (@($Lines -match "Destroyed GLFW window: ")[-1] -notmatch " - running on $($ApiNames[$Other])$") { return "the window title does not name the API that runs" }
    # Only a click closes it, and then it stays closed.
    if ($Closed.Count -ne [int]!$Case["Draws"]) { return "the notice was closed $($Closed.Count) times" }
    if (!$Case["Draws"]) { return }
    $Bytes = [System.IO.File]::ReadAllBytes($Capture)
    $Colors = [System.Collections.Generic.HashSet[int]]::new()
    for ($Index = 54; $Index + 4 -le $Bytes.Length; $Index += 4 * 997) { [void]$Colors.Add([BitConverter]::ToInt32($Bytes, $Index)) }
    if ($Colors.Count -lt 32) { return "the viewport picture holds only $($Colors.Count) colours" }
}

function Get-CrashReport { Get-ChildItem $CrashDirectory -Filter *.txt -ErrorAction SilentlyContinue | ForEach-Object FullName }

$Failures = [System.Collections.Generic.List[string]]::new()
Save-EditorState $Root
try {
    [void](New-Item -ItemType Directory -Force (Split-Path $DamagedProject))
    [System.IO.File]::WriteAllText($DamagedProject, "damaged`n")
    foreach ($Name in $Backend) {
        # A hosted machine may have no Vulkan driver, and then nothing can take over there.
        $Other = if ($Name -eq "D3D12") { "Vulkan" } else { "D3D12" }
        $Alone = Invoke-BoundedProcess -FilePath (Join-Path $Bin "Editor/Editor.exe") -Arguments @("--smoke-test", $ApiFlags[$Other]) -Label "$Other alone" -TimeoutSeconds $ChildTimeoutSeconds
        $OtherStarts = !$Alone.TimedOut -and $Alone.ExitCode -eq 0
        foreach ($Program in @("Editor", "Sandbox")) {
            foreach ($Case in $Cases + @(Get-PersonCase $Name $Program | ForEach-Object { $_.Person = $true; $_ })) {
                # Only the Editor has a presentation.
                if ($Case.Name -eq "presentation" -and $Program -eq "Sandbox") { continue }
                $Person = [bool]$Case["Person"]
                if ($Person -and !$OtherStarts -and $Case["Tries"] -ne 1) {
                    Write-Warning "RendererStartFailureV1 backend=$Name program=$Program case=$($Case.Name) result=skipped ($Other does not start on this machine)"
                    continue
                }
                $Label = "$Name $Program start failure: $($Case.Name)"
                $Log = Join-Path $LogDirectory "start-failure-$Name-$Program-$($Case.Name).log"
                if (Test-Path $Log) { Remove-Item -LiteralPath $Log }
                $Arguments = @("--smoke-test") + $(if ($Name -eq "Vulkan" -and !$Person) { "--renderer-vulkan" }) + $Case.Arguments
                if ($Name -eq "Vulkan" -and $Case.Name -eq "check") { $Arguments += $VulkanCheckFlags }
                # One file for both streams keeps the order a terminal shows. The command goes
                # through the environment because cmd does not read escaped quotes.
                $Quoted = @(Join-Path $Bin "$Program/$Program.exe") + @($Arguments | Where-Object { $_ }) | ForEach-Object { '"' + $_ + '"' }
                $env:SPIRAL_START_COMMAND = ($Quoted -join ' ') + ' > "' + $Log + '" 2>&1'
                $ReportsBefore = @(Get-CrashReport)
                $ProjectBefore = $null
                if ($Case["Draws"]) {
                    if (Test-Path $Capture) { Remove-Item -LiteralPath $Capture }
                    [void](New-Item -ItemType Directory -Force (Split-Path $Project))
                    $Create = Invoke-BoundedProcess -FilePath (Join-Path $Bin "Editor/Editor.exe") -Arguments @("--headless", "--smoke-test", "--project-save-smoke", "--project=$Project") -Label "$Label project" -TimeoutSeconds $ChildTimeoutSeconds
                    if ($Create.TimedOut -or $Create.ExitCode -ne 0) { throw "[$Label] could not create the project" }
                    $ProjectBefore = (Get-FileHash $Project).Hash
                }
                # The layer reports every Vulkan object that is alive when its device goes.
                if ($Case["NoVulkanDriver"]) { $env:VK_DRIVER_FILES = Join-Path $Root "output/no-such-driver.json" }
                $Validated = $Person -and !$Case["Crash"] -and (Enable-VulkanValidation)
                $Result = Invoke-BoundedProcess -FilePath $env:ComSpec -Arguments @("/d", "/c", "%SPIRAL_START_COMMAND%") -Label $Label -TimeoutSeconds $ChildTimeoutSeconds
                Restore-VulkanValidation
                Remove-Item Env:VK_DRIVER_FILES -ErrorAction SilentlyContinue
                $NewReports = @(Get-CrashReport | Where-Object { $_ -notin $ReportsBefore })
                $Lines = @(Get-Content $Log)
                $Last = [string]$Lines[-1]
                $ExpectedExit = if ($Case["Crash"]) { 139 } elseif ($Case["Runs"]) { 0 } else { 1 }
                $ExpectedReports = if ($Case["Crash"]) { 1 } else { 0 }
                $Reason = if ($Case["Runs"]) { "[Engine] Log shutdown" } else { $Case.Reason }
                $UsesVulkan = @($Lines -match "VK_LAYER_KHRONOS_validation|CURRENT-VALIDATION-ENABLED").Count -gt 0
                $PersonProblem = if ($Person -and !$Result.TimedOut) { Get-PersonProblem $Case $Name $Program $Lines }
                if ($Validated -and $UsesVulkan) { try { Assert-VulkanValidationClean $Lines $Label } catch { $PersonProblem = $_.Exception.Message } }
                $Problem = if ($Result.TimedOut) { "timed out" }
                    elseif ($Result.ExitCode -ne $ExpectedExit) { "exit code $($Result.ExitCode), expected $ExpectedExit" }
                    elseif (!$Last.Contains($Reason)) { "last line does not hold '$Reason'" }
                    elseif ($NewReports.Count -ne $ExpectedReports) { "$($NewReports.Count) crash reports, expected $ExpectedReports" }
                    elseif (!$Person -and ($Lines -match "could not start, trying|FailureMessageV1")) { "a script's run changed its API or opened a window" }
                    elseif ($PersonProblem) { $PersonProblem }
                    elseif ($ProjectBefore -and (Get-FileHash $Project).Hash -ne $ProjectBefore) { "the project's settings changed" }
                    elseif ($Case["ReportHolds"] -and (Get-Content -Raw $NewReports[0]) -notmatch $Case.ReportHolds) { "the crash report does not name the backend that runs" }
                    elseif ($Case["Crash"] -and !$Person -and $Action -like "vs*" -and (Get-Content -Raw $NewReports[0]) -notmatch "NVRHIRenderBackend::InitializeDevice") { "the crash report does not name the function" }
                Write-Host "RendererStartFailureV1 backend=$Name program=$Program case=$($Case.Name) exit=$($Result.ExitCode) crashReports=$($NewReports.Count) result=$(if ($Problem) { "fail ($Problem)" } else { 'pass' }) last=$Last"
                if ($Problem) { $Failures.Add("$Label $Problem") }
            }
        }
    }
    # The real message window. A person's launch: none of the marks of an agent shell or of
    # a script, and no smoke flag. Everything it shows stays on the other desktop.
    Add-Type -Path (Join-Path $PSScriptRoot "HiddenDesktopRun.cs")
    $Marks = @("CLAUDECODE", "CODEX_THREAD_ID", "GE_BACKGROUND_WINDOW")
    $Saved = @{}
    foreach ($Mark in $Marks) { if (Test-Path "Env:$Mark") { $Saved[$Mark] = (Get-Item "Env:$Mark").Value; Remove-Item "Env:$Mark" } }
    try {
        foreach ($Program in @("Editor", "Sandbox")) {
            $Log = Join-Path $LogDirectory "start-failure-window-$Program.log"
            if (Test-Path $Log) { Remove-Item -LiteralPath $Log }
            $Command = '"{0}" /d /s /c ""{1}" --renderer-fail-at=device > "{2}" 2>&1"' -f $env:ComSpec, (Join-Path $Bin "$Program/$Program.exe"), $Log
            $Result = [HiddenDesktopRun]::Run($Command, $ChildTimeoutSeconds * 1000)
            $Last = [string]@(Get-Content $Log)[-1]
            $Text = $Result.Text -replace "`r", ""
            $Expected = "Spiral $Program could not start.`n`n" + ($Last -replace "^.*Stopped: ")
            $Problem = if ($Result.TimedOut) { "timed out" }
                elseif ($Result.Title -cne "Spiral $Program") { "the window's title is '$($Result.Title)'" }
                elseif ($Text -cne $Expected -or $Text -notmatch "failed on purpose at: device") { "the window's text is '$Text'" }
                elseif ($Result.ExitCode -ne 1) { "exit code $($Result.ExitCode), expected 1" }
                elseif ($Result.WindowsOnOwnDesktop) { "a window reached the caller's desktop" }
            Write-Host "RendererStartFailureV1 program=$Program case=message-window exit=$($Result.ExitCode) title=$($Result.Title) result=$(if ($Problem) { "fail ($Problem)" } else { 'pass' }) text=$($Text -replace "`n", '|')"
            if ($Problem) { $Failures.Add("$Program message window $Problem") }
        }
    } finally {
        foreach ($Mark in $Saved.Keys) { Set-Item "Env:$Mark" $Saved[$Mark] }
    }
} finally {
    Remove-Item Env:SPIRAL_START_COMMAND -ErrorAction SilentlyContinue
    Restore-EditorState $Root
}
if ($Failures.Count) { throw "Renderer start failures did not end cleanly:`n$($Failures -join "`n")" }
Write-Host "Renderer start failure test passed"
