param([Parameter(Mandatory=$true)][string]$OutputRoot,[Parameter(Mandatory=$true)][string]$SessionScript)
$ErrorActionPreference='Stop'
$scriptPath=(Resolve-Path -LiteralPath $SessionScript).Path
$fixture=Join-Path $OutputRoot ('launcher-fixture-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $fixture | Out-Null
foreach($name in @('kinoko_modern_gpu.exe','6kinoko_a.dat','6kinoko_b.dat','6kinoko_c.dat','marisaA.dat','keyconfig.dat','input-actions.cfg')) {
    [IO.File]::WriteAllText((Join-Path $fixture $name),('fixture only, never execute: '+$name))
}
foreach($name in @('fonts','shaders')) {
    New-Item -ItemType Directory -Path (Join-Path $fixture $name) | Out-Null
    [IO.File]::WriteAllText((Join-Path $fixture "$name/fixture"),'test asset')
}
& $scriptPath -Mode record -BaseDir $fixture -PrepareOnly
$session=[IO.File]::ReadAllText((Join-Path $fixture 'recordings/last-session.txt')).Trim()
foreach($name in @('kinoko_modern_gpu.exe','6kinoko_a.dat','6kinoko_b.dat','6kinoko_c.dat','fonts','shaders')) {
    if(Test-Path -LiteralPath (Join-Path $session "initial/$name")) {throw "Resource duplicated: $name"}
    if(Test-Path -LiteralPath (Join-Path $session "record/$name")) {throw "Resource duplicated in run: $name"}
}
$original=[IO.File]::ReadAllText((Join-Path $fixture 'marisaA.dat'))
[IO.File]::WriteAllText((Join-Path $session 'record/marisaA.dat'),'changed during recording')
[IO.File]::WriteAllText((Join-Path $fixture 'marisaA.dat'),'changed outside session')
[IO.File]::WriteAllText((Join-Path $session 'record/session.krec'),'launcher test only; runtime validates real replay bytes separately')
& $scriptPath -Mode play -BaseDir $fixture -Session $session -PrepareOnly
$play=Get-ChildItem -LiteralPath $session -Directory -Filter 'play-*' | Select-Object -First 1
if(Test-Path -LiteralPath (Join-Path $play.FullName 'session.krec')) {throw 'Playback duplicated recording'}
$launch=Get-Content -LiteralPath (Join-Path $play.FullName 'launch-arguments.json') -Raw | ConvertFrom-Json
if($launch.executable -cne (Join-Path $fixture 'kinoko_modern_gpu.exe')) {throw 'Not using original executable'}
if($launch.arguments -notcontains (Join-Path $session 'record/session.krec')) {throw 'Not using original replay file'}
if([IO.File]::ReadAllText((Join-Path $play.FullName 'marisaA.dat')) -cne $original) {throw 'Playback did not restore initial save'}
if([IO.File]::ReadAllText((Join-Path $fixture 'marisaA.dat')) -cne 'changed outside session') {throw 'Launcher modified normal save'}

# Intercept launch without executing the fixture. Even a failed launch must restore the caller.
& {
    function Start-Process {
        param([string]$ArgumentList)
        if ($env:KINOKO_MOD_CATALOG -or $env:KINOKO_MOD_STAGE) { throw 'Mod environment leaked into replay' }
        $detailsDirectory = [IO.Path]::GetDirectoryName($env:KINOKO_REPLAY_DETAILS)
        if ([IO.Path]::GetFileName($env:KINOKO_REPLAY_DETAILS) -cne 'replay-details.log' -or
            -not $ArgumentList.Contains('"--save-dir" "' + $detailsDirectory + '"')) {
            throw 'Replay details not isolated in the current run'
        }
        throw 'Simulated launch failure'
    }
    $catalog = $env:KINOKO_MOD_CATALOG
    $stage = $env:KINOKO_MOD_STAGE
    $details = $env:KINOKO_REPLAY_DETAILS
    try {
        $env:KINOKO_MOD_CATALOG = 'missing-catalog.tsv'
        $env:KINOKO_MOD_STAGE = '@choose'
        $env:KINOKO_REPLAY_DETAILS = 'original.krec'
        try {
            & $scriptPath -Mode play -BaseDir $fixture -Session $session
            throw 'Expected to intercept the launch'
        } catch {
            if ($_.Exception.Message -cne 'Simulated launch failure') { throw }
        }
        if ($env:KINOKO_MOD_CATALOG -cne 'missing-catalog.tsv' -or $env:KINOKO_MOD_STAGE -cne '@choose' -or
            $env:KINOKO_REPLAY_DETAILS -cne 'original.krec') { throw 'Caller environment was not restored' }
    } finally {
        $env:KINOKO_MOD_CATALOG = $catalog
        $env:KINOKO_MOD_STAGE = $stage
        $env:KINOKO_REPLAY_DETAILS = $details
    }
}

[IO.File]::AppendAllText((Join-Path $session 'initial/marisaA.dat'),'tamper')
$rejected=$false
try { & $scriptPath -Mode play -BaseDir $fixture -Session $session -PrepareOnly } catch { $rejected=$true }
if(-not $rejected) {throw 'Changed snapshot was accepted'}
[IO.File]::WriteAllText((Join-Path $session 'initial/marisaA.dat'),$original)
[IO.File]::AppendAllText((Join-Path $fixture 'kinoko_modern_gpu.exe'),'tamper')
$rejected=$false
try { & $scriptPath -Mode play -BaseDir $fixture -Session $session -PrepareOnly } catch { $rejected=$true }
if(-not $rejected) {throw 'Changed executable was accepted'}
Write-Output "Launcher isolation, copied-file hashes and snapshot rejection passed; retained: $fixture"
