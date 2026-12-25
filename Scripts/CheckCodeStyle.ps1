param()

$ErrorActionPreference = "Stop"

$Root = Resolve-Path (Join-Path $PSScriptRoot "..")
$Checker = Join-Path $Root "tools/check_code_style.py"

$Python = Get-Command python -ErrorAction SilentlyContinue
if (!$Python) {
    $Python = Get-Command python3 -ErrorAction SilentlyContinue
}

if (!$Python) {
    throw "Python 3 was not found on PATH. Install Python 3 to run the code style check."
}

# A test that starts the Editor must not read the settings left in output/editor.
if ((Get-Content -Raw (Join-Path $PSScriptRoot "IsolatedEditorState.ps1")) -notmatch 'EditorStateParts = @\([^)]*"editor"') {
    throw "IsolatedEditorState.ps1 no longer sets the Editor settings aside."
}
foreach ($Test in Get-ChildItem $PSScriptRoot -Filter "Test*.ps1") {
    $Text = Get-Content -Raw $Test.FullName
    if ($Text -match 'Editor[/\\]Editor\.exe' -and $Text -notmatch '(?m)^\s*Save-EditorState ') {
        throw "$($Test.Name) starts the Editor without Save-EditorState (IsolatedEditorState.ps1)."
    }
}

& $Python.Source $Checker
if ($LASTEXITCODE -ne 0) {
    throw "Code style check failed with exit code $LASTEXITCODE."
}
