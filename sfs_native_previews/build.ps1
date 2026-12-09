param(
    [Parameter(Mandatory)] [string] $GameDirectory,
    [Parameter(Mandatory)] [string] $OutputDirectory
)

$ErrorActionPreference = 'Stop'
$managed = Join-Path $GameDirectory 'Spaceflight Simulator_Data\Managed'
$compiler = Join-Path $env:WINDIR 'Microsoft.NET\Framework64\v4.0.30319\csc.exe'
if (!(Test-Path -LiteralPath $compiler -PathType Leaf)) { throw 'The .NET Framework C# compiler was not found.' }
$references = @(
    'mscorlib.dll', 'System.dll', 'System.Core.dll', 'netstandard.dll', 'Newtonsoft.Json.dll',
    'Assembly-CSharp.dll', 'UnityEngine.CoreModule.dll', 'UnityEngine.ImageConversionModule.dll'
)
$referenceArgs = foreach ($name in $references) {
    $path = Join-Path $managed $name
    if (!(Test-Path -LiteralPath $path -PathType Leaf)) { throw "Missing game assembly $name." }
    "/reference:$path"
}
[IO.Directory]::CreateDirectory([IO.Path]::GetFullPath($OutputDirectory)) | Out-Null
$output = Join-Path ([IO.Path]::GetFullPath($OutputDirectory)) 'NativePartPreviews.dll'
& $compiler /nologo /noconfig /nostdlib /target:library /optimize "/out:$output" @referenceArgs (Join-Path $PSScriptRoot 'NativePartPreviews.cs')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Output $output
