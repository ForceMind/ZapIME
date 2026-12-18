# SPDX-License-Identifier: GPL-3.0-only
param([string]$Stage, [string]$ManifestUrl = '', [string]$PublicKeyXml = '')
$ErrorActionPreference = 'Stop'
$dir = (Resolve-Path -LiteralPath $Stage).Path
$build = Split-Path $dir -Parent
$csc = Join-Path $env:WINDIR 'Microsoft.NET/Framework64/v4.0.30319/csc.exe'
$id = (git rev-parse HEAD).Substring(0,7)
$sequence = git show -s --format=%ct HEAD
if ($id -cnotmatch '^[a-f0-9]{7}$' -or $sequence -cnotmatch '^[0-9]+$') { throw 'Invalid build metadata' }
if ($ManifestUrl -or $PublicKeyXml) {
    if ($ManifestUrl -cnotmatch '\Ahttps://[A-Za-z0-9.-]+/[A-Za-z0-9._/-]+\z' -or
        $PublicKeyXml -cnotmatch '\A<RSAKeyValue><Modulus>[A-Za-z0-9+/]{512}</Modulus><Exponent>AQAB</Exponent></RSAKeyValue>\z') {
        throw 'An HTTPS URL and a public RSA-3072 key are required together'
    }
}
$files = @('ZapIMETsf.dll','current.txt','LICENSE','nlohmann-json-LICENSE.MIT')
foreach ($hash in [IO.File]::ReadAllLines("$dir\current.txt")) {
    if ($hash -cnotmatch '^[0-9a-f]{64}$') { throw 'Invalid service hash' }
    $files += "ZapIMEHost-$hash.exe"
}
foreach ($tree in 'EngineResources','third_party','rust-licenses') {
    $files += Get-ChildItem -LiteralPath "$dir\$tree" -Recurse -File | ForEach-Object {
        $_.FullName.Substring($dir.Length+1).Replace('\','/')
    }
}
$lines = foreach ($name in ($files | Sort-Object)) {
    (Get-FileHash -Algorithm SHA256 -LiteralPath "$dir\$name").Hash.ToLowerInvariant() + '  ' + $name
}
[IO.File]::WriteAllLines("$dir\payload.txt", [string[]]$lines, [Text.UTF8Encoding]::new($false))
$digest = (Get-FileHash -Algorithm SHA256 -LiteralPath "$dir\payload.txt").Hash.ToLowerInvariant()
$metadata = @"
namespace ZapIME {
    internal static class Build {
        public const string Id = "$id", Version = "开发版 $id", PayloadHash = "$digest";
        public const string Url = "$ManifestUrl", PublicKey = "$PublicKeyXml";
        public const long Sequence = ${sequence}L;
    }
}
"@
[IO.File]::WriteAllText("$build\SetupBuild.cs", $metadata, [Text.UTF8Encoding]::new($false))
$src = Join-Path $PSScriptRoot '../platforms/windows/update'
$common = @('/nologo','/platform:x64','/optimize+','/codepage:65001','/warnaserror+',
    '/r:System.Windows.Forms.dll','/r:System.Drawing.dll','/r:System.Web.Extensions.dll',
    "$build\SetupBuild.cs","$src\Program.cs","$src\SetupForm.cs","$src\Installation.cs","$src\Feed.cs","$src\Updates.cs")
& $csc /target:winexe "/out:$dir\ZapIMESetup.exe" @common
if ($LASTEXITCODE -ne 0) { throw 'Installer compilation failed' }
& $csc /target:exe /define:W7_TEST /main:ZapIME.Tests "/out:$build\ZapIMEUpdateTests.exe" @common "$src\FeedTests.cs" "$src\Tests.cs"
if ($LASTEXITCODE -ne 0) { throw 'Update tests compilation failed' }
