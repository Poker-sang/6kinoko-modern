param([switch]$AllowArchive)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
if (Test-Path -LiteralPath (Join-Path $repo '.git')) {
    $revision = & git -C $repo rev-parse --verify HEAD
    if ($LASTEXITCODE -ne 0) { throw 'Cannot identify source revision' }
    $changes = & git -C $repo status --porcelain --untracked-files=no
    if ($LASTEXITCODE -ne 0 -or $changes) { throw 'Commit tracked changes before recording a build' }
} elseif ($AllowArchive) {
    $revision = (Get-Content -LiteralPath (Join-Path $repo 'SOURCE_REVISION.txt') -Raw).Trim()
} else {
    throw 'Recorded builds require a Git checkout'
}
if ($revision -notmatch '^[0-9a-f]{40}$') { throw 'Invalid source revision' }
$revision
