param(
    [Parameter(Mandatory=$true)][ValidateSet('act-load','text-stage')][string]$Series,
    [Parameter(Mandatory=$true)][string]$Name,
    [Parameter(Mandatory=$true)][int]$Batch,
    [Parameter(Mandatory=$true)][string]$SourceDir,
    [string]$Generator
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$record = "docs/$Series-continuation-20260923/BATCH$Batch.md"
$path = Join-Path $repo $record
if (Test-Path -LiteralPath $path) { throw "Batch record already exists: $path" }

function Get-KinokoHandoffBranch {
    $branchName = & git -C $repo branch --show-current
    if ($LASTEXITCODE -ne 0 -or -not $branchName) { throw 'Batch handoff requires a local branch' }
    $urls = @(& git -C $repo remote get-url --push --all origin)
    if ($LASTEXITCODE -ne 0 -or $urls.Count -ne 1 -or
        $urls[0] -notmatch '^(https://github\.com/|git@github\.com:|ssh://git@github\.com/)Poker-sang/6kinoko-modern(\.git)?$') {
        throw 'Batch handoff requires the 6kinoko-modern origin'
    }
    return $branchName
}

$sourceRevision = Join-Path $PSScriptRoot 'build_revision.ps1'
$revision = & $sourceRevision
$branch = Get-KinokoHandoffBranch
& (Join-Path $PSScriptRoot 'build_staged.ps1') -Name $Name -SourceDir $SourceDir -Generator $Generator
$tree = "build-runs/$Name"
$manifest = Get-Content -LiteralPath (Join-Path $repo "$tree/artifacts.json") -Raw -Encoding utf8 | ConvertFrom-Json
$executable = 'kinoko_modern_gpu.exe'
$entries = @($manifest.files | Where-Object name -eq $executable)
$digest = (Get-FileHash -LiteralPath (Join-Path $repo "runtime-builds/$Name/$executable") -Algorithm SHA256).Hash
if (-not $manifest.full_build_succeeded -or -not $manifest.dat_staging_verified -or
    $manifest.source_commit -ne $revision -or $entries.Count -ne 1 -or $entries[0].sha256 -ne $digest) {
    throw "Incomplete or stale build manifest: $tree/artifacts.json"
}
if ((Get-KinokoHandoffBranch) -cne $branch -or (& $sourceRevision) -ne $revision) {
    throw 'Source branch or revision changed during compilation'
}

$message = @"
# Batch $Batch - $Name

Source committed before build: $revision.
Build: $tree.
EXE: runtime-builds/$Name/$executable.
SHA256: $digest.

Quiet Win32 Release configure and full build succeeded, including contract compilation.
Three original DATs were staged beside EXE and size/SHA256 verified.
No game, CTest, contract executable or local automated test was executed.
All earlier artifacts retained. Existing compiler warnings remain.
"@

# A concurrent build may have recorded this batch while compilation was running.
$stream = [System.IO.File]::Open($path, [System.IO.FileMode]::CreateNew, [System.IO.FileAccess]::Write)
try {
    $bytes = [System.Text.Encoding]::UTF8.GetBytes($message + [Environment]::NewLine)
    $stream.Write($bytes, 0, $bytes.Length)
} finally {
    $stream.Dispose()
}
$subject = if ($Series -eq 'act-load') { 'ACT load' } else { 'text/stage' }
& git -C $repo add -- $record
if ($LASTEXITCODE -ne 0) { throw "Cannot stage $record" }
& git -C $repo commit --only -m "Record $subject batch $Batch quiet build and DAT handoff" -- $record
if ($LASTEXITCODE -ne 0) { throw "Cannot commit $record" }
$handoff = & git -C $repo rev-parse --verify HEAD
if ($LASTEXITCODE -ne 0) { throw 'Cannot identify handoff commit' }
$parent = & git -C $repo rev-parse --verify "$handoff^"
if ($LASTEXITCODE -ne 0 -or $parent -ne $revision -or (Get-KinokoHandoffBranch) -cne $branch) {
    throw 'Branch or parent commit changed before handoff'
}
& git -C $repo push origin ("{0}:refs/heads/{1}" -f $handoff, $branch)
exit $LASTEXITCODE
