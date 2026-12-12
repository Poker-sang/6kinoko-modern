param(
    [Parameter(Mandatory=$true)][string]$Name,
    [Parameter(Mandatory=$true)][int]$Batch,
    [Parameter(Mandatory=$true)][string]$SourceDir,
    [string]$Generator
)
$ErrorActionPreference='Stop'
& (Join-Path $PSScriptRoot 'build_continuation.ps1') -Series 'text-stage' @PSBoundParameters
exit $LASTEXITCODE
