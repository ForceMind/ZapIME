# SPDX-License-Identifier: GPL-3.0-only
param([string]$Stage, [string]$ManifestUrl = '', [string]$PublicKeyXml = '', [string]$AccountConfig = '', [string]$BuiltinAccountServer = '')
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
$files = @('ZapIMETsf.dll','current.txt','LICENSE','nlohmann-json-LICENSE.MIT','ZapIMEAccountData.exe')
if ($BuiltinAccountServer) {
    if ($AccountConfig -or $BuiltinAccountServer -cnotmatch '\Ahttps://[a-z0-9.-]+(?::[1-9][0-9]{0,4})?/?\z') { throw 'Expected one built-in HTTPS server origin' }
    $origin = $BuiltinAccountServer.TrimEnd('/')
    $AccountConfig = Join-Path $build 'builtin-account-config.json'
    $builtin = [ordered]@{server=$origin; issuer="$origin/account"; audience=$origin; client_id='zapime-native'; authorization_endpoint="$origin/console/auth/authorize"; token_endpoint="$origin/console/auth/token"; user_center="$origin/console/"}
    [IO.File]::WriteAllText($AccountConfig, ($builtin | ConvertTo-Json -Compress), [Text.UTF8Encoding]::new($false))
}
if ($AccountConfig) {
    $files += 'account-config.json'
    $public = Get-Content -Raw -Encoding UTF8 -LiteralPath $AccountConfig | ConvertFrom-Json
    $fields = 'server','issuer','audience','client_id','authorization_endpoint','token_endpoint','user_center'
    if (@($public.PSObject.Properties).Count -ne $fields.Count) { throw 'Only public account fields are allowed' }
    foreach ($field in $fields) {
        if ($public.$field -isnot [string] -or [string]::IsNullOrWhiteSpace($public.$field)) { throw "Invalid $field" }
        if ($field -ne 'client_id' -and $public.$field -cnotmatch '\Ahttps://[^@?#\s]+\z') { throw "Invalid $field URL" }
    }
    [IO.File]::WriteAllText("$dir\account-config.json", ($public | Select-Object -Property $fields | ConvertTo-Json -Compress), [Text.UTF8Encoding]::new($false))
} elseif (Test-Path -LiteralPath "$dir\account-config.json") {
    throw 'Use a clean stage or supply an explicit public account configuration'
}
foreach ($hash in [IO.File]::ReadAllLines("$dir\current.txt")) {
    if ($hash -cnotmatch '^[0-9a-f]{64}$') { throw 'Invalid service hash' }
    $files += "ZapIMEHost-$hash.exe"
}
# Unpackaged XAML resolves PRI assets beside the process executable.
foreach ($pri in (Get-ChildItem -LiteralPath "$dir\Fluent" -File -Filter '*.pri')) {
    if ($pri.Name -notmatch '^(resources|ZapIME\.Fluent|Microsoft\.[A-Za-z0-9._-]+)\.pri$') { throw "Unexpected PRI name $($pri.Name)" }
    Copy-Item -LiteralPath $pri.FullName -Destination $dir -Force
    $files += $pri.Name
    Write-Output "Manager resource $($pri.Name)"
}
foreach ($tree in 'Fluent','EngineResources','third_party','rust-licenses') {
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
$account = Join-Path $PSScriptRoot '../platforms/windows/account'
$icon = Join-Path $PSScriptRoot '../platforms/windows/ZapIME.ico'
$common = @('/nologo','/platform:x64','/optimize+','/codepage:65001','/warnaserror+',
    '/r:System.Windows.Forms.dll','/r:System.Drawing.dll','/r:System.Web.Extensions.dll','/r:Microsoft.CSharp.dll',
    "/win32icon:$icon",
    "$build\SetupBuild.cs","$src\Program.cs","$src\SetupForm.cs","$src\Installation.cs","$src\Feed.cs","$src\Updates.cs")
$common += @('/r:System.Security.dll', "$account\Identity.cs", "$account\AccountServer.cs",
    "$account\AccountWorker.cs", "$account\AccountStorage.cs", "$account\AccountRoutes.cs", "$account\Transfer.cs")
& $csc /target:winexe "/out:$dir\ZapIMESetup.exe" @common
if ($LASTEXITCODE -ne 0) { throw 'Installer compilation failed' }
& $csc /target:exe /define:W7_TEST /main:ZapIME.Tests "/out:$build\ZapIMEUpdateTests.exe" @common "$src\FeedTests.cs" "$src\Tests.cs"
if ($LASTEXITCODE -ne 0) { throw 'Update tests compilation failed' }
& $csc /target:exe /define:W8_TEST /main:ZapIMEAccount.AccountTests "/out:$build\ZapIMEAccountTests.exe" @common "$account\IdentityTests.cs" "$account\AccountTests.cs"
if ($LASTEXITCODE -ne 0) { throw 'Account tests compilation failed' }
& "$build\ZapIMEAccountTests.exe" "$dir"
if ($LASTEXITCODE -ne 0) { throw 'Isolated account tests failed' }
