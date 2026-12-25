param(
    [ValidateSet("Debug", "Release", "Dist")][string]$Configuration = "Debug",
    [ValidateRange(10, 3600)][int]$TimeoutSeconds = 600
)

$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "IsolatedEditorState.ps1")
$EditorStateRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
Save-EditorState $EditorStateRoot
try {
. (Join-Path $PSScriptRoot "InvokeBoundedProcess.ps1")
$Root = Resolve-Path (Join-Path $PSScriptRoot "..")
$Editor = Join-Path $Root "bin/$Configuration-windows-x86_64/Editor/Editor.exe"
if (!(Test-Path -LiteralPath $Editor)) { throw "Editor executable not found: $Editor" }

$temporary = Join-Path $Root ("output/live-d3d12-pipeline-rebuild-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $temporary | Out-Null
$source = Join-Path $Root "Engine/Shaders/EditorViewport.hlsl"
$copy = Join-Path $temporary "EditorViewport.live.hlsl"
Copy-Item -LiteralPath $source -Destination $copy
$original = [IO.File]::ReadAllText($copy)

function Require-Marker([string]$Log, [string]$Pattern, [string]$Description) {
    if ($Log -notmatch $Pattern) { throw "Missing $Description. Evidence: $temporary" }
}

try {
    # Each edit follows the marker that the revision before it was handled, so a slow compile is never overtaken.
    $edits = [System.Collections.Generic.Queue[string[]]]::new()
    $edits.Enqueue(@('LivePipelineRebuildV1 status=published requestedRevision=1 ', "$original// a valid edit`n"))
    $edits.Enqueue(@('LivePipelineRebuildV1 status=published requestedRevision=2 ', 'this is deliberately invalid Slang'))
    $edits.Enqueue(@('Last valid D3D12 viewport pipeline remains active', $original))
    $result = Invoke-BoundedProcess -FilePath $Editor -Label "Live D3D12 pipeline rebuild" -TimeoutSeconds $TimeoutSeconds -Arguments @(
        "--live-d3d12-pipeline-rebuild-smoke",
        "--smooth-frametime-candidate-smoke",
        "--smooth-frametime-target-fps=60",
        "--viewport-shader-path=$copy"
    ) -OnLine {
        param($Line, $Process)
        if ($edits.Count -and $Line -match $edits.Peek()[0]) { [IO.File]::WriteAllText($copy, $edits.Dequeue()[1]) }
    }
    $log = $result.Output -join "`n"
    [IO.File]::WriteAllText((Join-Path $temporary "editor.log"), $log)
    if ($result.TimedOut -or $result.ExitCode -ne 0) { throw "Editor ended with exit code $($result.ExitCode), timed out: $($result.TimedOut). Evidence: $temporary" }
    Require-Marker $log 'D3D12LivePipelineRebuildV1 status=published requestedRevision=1 generation=1' 'initial live pipeline publication'
    Require-Marker $log 'D3D12LivePipelineRebuildV1 status=published requestedRevision=2 generation=2' 'valid live pipeline replacement'
    Require-Marker $log 'PortableShaderTerminalV1 status=failure' 'invalid Slang rejection'
    Require-Marker $log 'Last valid D3D12 viewport pipeline remains active' 'last-known-good retention'
    Require-Marker $log 'D3D12LivePipelineRebuildV1 status=published requestedRevision=4 generation=3' 'restored live pipeline publication'
    Require-Marker $log 'Application stopped after 900 frame\(s\)' 'bounded application-managed stop'
    Require-Marker $log '\[Engine\] Log shutdown' 'complete application teardown'
    Write-Host "Live D3D12 pipeline rebuild smoke passed: $temporary"
}
finally {
    if (Test-Path -LiteralPath $copy) { [IO.File]::WriteAllText($copy, $original) }
}
} finally { Restore-EditorState $EditorStateRoot }
