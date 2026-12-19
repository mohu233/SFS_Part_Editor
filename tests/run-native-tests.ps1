# Run the Qt regression suites without creating any desktop windows.
[CmdletBinding()]
param(
    [ValidateSet("native-editor-test","native-blueprint-test","native-visual-test","modadvanced-test",
                 "native-tools-test","native-integration-test","native-model-test")]
    [string[]]$Suite = @("native-editor-test","native-blueprint-test","native-visual-test",
                         "modadvanced-test","native-tools-test","native-integration-test","native-model-test"),
    [int]$Jobs = 4,
    [string]$BuildRoot = "",
    [switch]$RequireExporter
)
$ErrorActionPreference = "Stop"
$project = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot "..")).Path
if (!$BuildRoot) { $BuildRoot = Join-Path $project "build/regression" }
$BuildRoot = [IO.Path]::GetFullPath($BuildRoot)
$qmake = (Get-Command qmake.exe -CommandType Application | Select-Object -First 1).Source
$make = (Get-Command mingw32-make.exe -CommandType Application | Select-Object -First 1).Source
if ($RequireExporter -and !(Test-Path -LiteralPath (Join-Path $project "sfs_export/bin/SFS-Solar-Pack-Exporter.exe"))) {
    throw "Build sfs_export/SFS-Solar-Pack-Exporter.spec before running the pack tests."
}
function Invoke-HiddenQtProcess([string]$Program,[string[]]$Arguments,[string]$Stage) {
    $outLog = Join-Path $directory "$Stage.stdout.log"
    $errLog = Join-Path $directory "$Stage.stderr.log"
    $process = Start-Process -FilePath $Program -ArgumentList $Arguments -WorkingDirectory $directory -Wait -PassThru -WindowStyle Hidden -RedirectStandardOutput $outLog -RedirectStandardError $errLog
    if ($process.ExitCode -ne 0) {
        Get-Content -LiteralPath $errLog -Tail 15
        Get-Content -LiteralPath $outLog -Tail 15
        throw "$name $Stage failed with exit code $($process.ExitCode). Logs in $directory"
    }
}
$oldPlatform = $env:QT_QPA_PLATFORM
$oldLogging = $env:QT_FORCE_STDERR_LOGGING
$oldFontDir = $env:QT_QPA_FONTDIR
try {
    $env:QT_QPA_PLATFORM = "offscreen"
    $env:QT_FORCE_STDERR_LOGGING = "1"
    $env:QT_QPA_FONTDIR = Join-Path $env:SystemRoot "Fonts"
    foreach ($name in $Suite) {
        $directory = Join-Path $BuildRoot $name
        New-Item -ItemType Directory -Path $directory -Force | Out-Null
        $pro = Join-Path $project "$name.pro"
        Invoke-HiddenQtProcess $qmake @("-o","Makefile",('"' + $pro + '"'),"-spec","win32-g++","CONFIG+=release") "qmake"
        Invoke-HiddenQtProcess $make @("-j$Jobs","release") "build"
        $tests = @(Get-ChildItem -LiteralPath (Join-Path $directory "bin") -Filter "*_test.exe" -File)
        if ($tests.Count -ne 1) { throw "Expected one test program under $directory/bin" }
        $log = Join-Path $directory "results.txt"
        try {
            Invoke-HiddenQtProcess $tests[0].FullName @("-o","results.txt,txt") "test"
        } finally {
            if (Test-Path -LiteralPath $log) {
                Get-Content -LiteralPath $log -Encoding UTF8 | Select-String 'FAIL!|QFATAL|^SKIP|^Totals:' |
                    ForEach-Object { Write-Output "$name  $($_.Line)" }
            }
        }
        if ($RequireExporter -and (Select-String -LiteralPath $log -Pattern '^SKIP' -Quiet)) { throw "Unexpected skipped test in $name" }
    }
} finally {
    $env:QT_QPA_PLATFORM = $oldPlatform
    $env:QT_FORCE_STDERR_LOGGING = $oldLogging
    $env:QT_QPA_FONTDIR = $oldFontDir
}
