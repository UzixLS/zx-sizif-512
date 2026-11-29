[CmdletBinding(PositionalBinding = $false)]
param(
    [Parameter(Position = 0)]
    [ValidateSet('run', 'build', 'clean', 'test', 'lint')]
    [string]$Target = 'run',
    [string]$MsysRoot,
    [switch]$Vcd,
    [ValidateSet(0, 1)]
    [int]$Lto = 1,
    [ValidateRange(1, 256)]
    [int]$Jobs = 4,
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$SimulatorArgs = @()
)

$ErrorActionPreference = 'Stop'
$roots = if ($PSBoundParameters.ContainsKey('MsysRoot')) {
    $MsysRoot
} else {
    'C:\msys64', 'C:\dev\msys64'
}
$MsysRoot = $roots | Where-Object {
    Test-Path -LiteralPath (Join-Path $_ 'usr\bin\bash.exe') -PathType Leaf
} | Select-Object -First 1
if (-not $MsysRoot) {
    throw "MSYS2 bash not found under $($roots -join ', '). Set -MsysRoot to the installation directory."
}
$bash = Join-Path $MsysRoot 'usr\bin\bash.exe'
$savedPath = $env:PATH
$savedMsysRoot = $env:MSYS2_ROOT
Push-Location $PSScriptRoot
try {
    $env:MSYS2_ROOT = $MsysRoot
    $makeTarget = if ($Target -eq 'run') {
        'build'
    }
    else {
        $Target
    }
    $trace = if ($Vcd) { 1 } else { 0 }
    & $bash --noprofile --norc -c 'export PATH=/ucrt64/bin:/usr/bin:$PATH; exec make "$@"' `
        'sizif-make' $makeTarget "TRACE=$trace" "LTO=$Lto" "JOBS=$Jobs"
    $result = $LASTEXITCODE
    if ($result -eq 0 -and $Target -eq 'run') {
        $env:PATH = (Join-Path $MsysRoot 'ucrt64\bin') + ';' + $savedPath
        $buildKind = if ($Vcd) { 'vcd' } else { 'release' }
        $executable = Join-Path $PSScriptRoot "obj_dir\$buildKind-lto$Lto\Vsizif.exe"
        & $executable @SimulatorArgs
        $result = $LASTEXITCODE
    }
}
finally {
    $env:PATH = $savedPath
    $env:MSYS2_ROOT = $savedMsysRoot
    Pop-Location
}
exit $result
