# The demo, live, from Windows PowerShell: the steps of live.sh, which explains them. Change both.
#   powershell -ExecutionPolicy Bypass -File demo/live.ps1
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
New-Item -ItemType Directory -Force out/trees | Out-Null
Copy-Item trees/*.yaml, mission.yaml out/trees/
Set-Content -Encoding ascii out/trees/hop.yaml @'
poseidon: 1
tree: hop
root: { type: MoveToWaypoint, ports: { target: { north: 8, east: 0, depth: 0 } } }
'@
$env:TREES = "$PWD/out/trees"
$compose = 'compose', '-f', '../deploy/compose.yaml'
$cli = $compose + 'run', '--rm', '-T', 'poseidon'

function Invoke-Docker {
    docker @args
    if ($LASTEXITCODE) { throw "failed: docker $args" }
}
function Invoke-Poseidon {
    Write-Host "+ poseidon $args"
    Invoke-Docker @cli @args
}
# Fails unless the command's output, errors included, has this text. Prints the lines that do.
function Assert-Output($text, [string[]]$command) {
    Write-Host "+ poseidon $command"
    $ErrorActionPreference = 'Continue'  # or the first line on stderr ends the script
    $found = docker @cli @command 2>&1 | ForEach-Object { "$_" } | Select-String -SimpleMatch $text
    if (-not $found) { throw "no '$text' from: poseidon $command" }
    $found.Line
}

try {
    Invoke-Docker @compose up --build --detach poseidon-core
    Invoke-Poseidon cores
    Invoke-Poseidon nodes
    Invoke-Poseidon trees
    Invoke-Poseidon start hop --watch
    Invoke-Poseidon take
    Write-Host '+ poseidon start demo --watch &'
    $demo = Start-Process docker ($cli + 'start', 'demo', '--watch') -NoNewWindow -PassThru
    $null = $demo.Handle  # or its ExitCode stays empty
    Start-Sleep 5
    Invoke-Poseidon tree demo
    Assert-Output ', live' 'set', 'demo', '4', 'target={north: 30, east: 20, depth: 5}'
    Assert-Output 'target={north: 30.0, east: 20.0, depth: 5.0}' 'tree', 'demo'
    $env:STATION = 'b'
    Invoke-Poseidon take
    $env:STATION = $null
    Assert-Output 'permission denied' 'set', 'demo', '4', 'speed=1'
    Assert-Output 'control is with station' 'state'
    Invoke-Poseidon stop
    $demo.WaitForExit()
    if ($demo.ExitCode -eq 0) { throw 'the demo was stopped, yet it succeeded' }
    Assert-Output 'demo stopped' 'state'
    Invoke-Docker @compose up --detach second-core
    for ($tries = 1; -not (docker @cli cores | Select-String '^auv2 '); $tries++) {
        if ($tries -ge 30) { throw 'the second Core did not join' }
        Start-Sleep 1
    }
    Invoke-Poseidon --core auv2 start hop --watch
    Assert-Output 'demo stopped' '--core', 'auv1', 'state'
} finally {
    docker @compose --profile team down
}
