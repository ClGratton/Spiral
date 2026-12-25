# The smokes load and save the Editor's default project under output/. Run them from
# an empty state and give the previous files back, so results do not depend on the Editor settings or the
# last run and a saved default project is never overwritten.
$script:EditorStateParts = @("assets", "editor", "projects", "scenes")

function Save-EditorState([string]$Root) {
    $Aside = Join-Path $Root "output/editor-state-aside"
    if (Test-Path $Aside) {
        throw "An earlier run left the Editor state in $Aside; move it back under output/ first."
    }
    New-Item -ItemType Directory -Force $Aside | Out-Null
    foreach ($Part in $script:EditorStateParts) {
        $Path = Join-Path $Root "output/$Part"
        if (Test-Path $Path) { [System.IO.Directory]::Move($Path, (Join-Path $Aside $Part)) }
    }
}

function Restore-EditorState([string]$Root) {
    $Aside = Join-Path $Root "output/editor-state-aside"
    foreach ($Part in $script:EditorStateParts) {
        $Path = Join-Path $Root "output/$Part"
        if (Test-Path $Path) { Remove-Item -LiteralPath $Path -Recurse -Force }
        $Saved = Join-Path $Aside $Part
        if (Test-Path $Saved) { [System.IO.Directory]::Move($Saved, $Path) }
    }
    Remove-Item -LiteralPath $Aside
}
