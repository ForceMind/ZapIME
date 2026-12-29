# SPDX-License-Identifier: GPL-3.0-only
param([string]$AccountConfig = '', [string]$BuiltinAccountServer = '')
$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
function Checked([scriptblock]$Command) {
    & $Command
    if ($LASTEXITCODE -ne 0) { throw "Native command failed: $Command" }
}
Checked { python scripts/verify_upstream.py }
# The unpackaged desktop UI ships with its runtime. Nothing is installed on the runner.
# PRI generation uses the Visual Studio packaging tasks, absent from dotnet MSBuild.
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$msbuild = & $vswhere -latest -products '*' -requires Microsoft.Component.MSBuild -find 'MSBuild\Current\Bin\MSBuild.exe' | Select-Object -First 1
if (!$msbuild) { throw 'Visual Studio MSBuild is required for the WinUI settings center' }
$publish = Join-Path $PWD 'target\windows-native\Release\Fluent'
Checked { & $msbuild platforms/windows/fluent/ZapIME.Fluent.csproj /restore /t:Publish /v:minimal /p:Configuration=Release /p:Platform=x64 "/p:PublishDir=$publish" }
foreach ($asset in 'ZapIME.Fluent.dll','hostfxr.dll','Microsoft.UI.Xaml.dll') {
    if (!(Test-Path -LiteralPath "target/windows-native/Release/Fluent/$asset")) { throw "Missing settings component $asset" }
}
$Stage = 'target/windows-native/Release'
# Registration-free WinRT activation reads the *process* manifest. Embed
# the SDK's generated activation entries in both native managers and probe.
$binary = [Text.Encoding]::UTF8.GetString([IO.File]::ReadAllBytes("$publish\ZapIME.Fluent.exe"))
$manifest = [regex]::Match($binary, '(?s)<assembly\s.*?</assembly>').Value
if (!$manifest) { throw 'Missing WinUI apphost manifest' }
[xml]$source = $manifest
[xml]$native = '<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0"/>'
$activated = @()
foreach ($node in $source.SelectNodes('//*[local-name()="file"]')) {
    $name = $node.GetAttribute('name')
    if ($name -notmatch '^[A-Za-z0-9._-]+\.dll$') { throw "Unexpected runtime component $name" }
    $activated += $name
    [void]$native.DocumentElement.AppendChild($native.ImportNode($node,$true))
    Write-Output "WinRT component $name"
}
Write-Output "WinRT registration count $($source.SelectNodes('//*[local-name()="activatableClass"]').Count)"
$native.Save("$PWD\target\windows-native\Settings.manifest")
foreach ($name in $activated) {
    Copy-Item -LiteralPath "$publish\$name" -Destination $Stage -Force
}
Copy-Item "$publish\*.pri" -Destination $Stage -Force
[IO.File]::WriteAllLines("$PWD\target\windows-native\activated.txt", [string[]]$activated)
Checked { cmake -S platforms/windows -B target/windows-native -A x64 }
if ($env:GITHUB_ACTIONS -eq 'true' -and $env:RUNNER_ENVIRONMENT -eq 'github-hosted' -and
    $env:GITHUB_RUN_ID -match '^[0-9]+$' -and $env:GITHUB_RUN_ATTEMPT -match '^[0-9]+$') {
    Checked { cmake --build target/windows-native --config Release --target ZapIMEFluentProbe }
    try { Checked { & "$Stage/ZapIMEFluentProbe.exe" } }
    finally {
        $trace = Join-Path ([IO.Path]::GetTempPath()) "zapime-ui-$env:GITHUB_RUN_ID.log"
        if (Test-Path -LiteralPath $trace) { Get-Content -LiteralPath $trace -TotalCount 24 }
    }
}
Checked { python scripts/fetch_resources.py --windows --stage "$Stage/EngineResources" }
Checked { python scripts/windows_first_frame.py "$Stage/EngineResources/msime-pinyin.db" "target/windows-native/FirstFrame.inc" }
Checked { cargo build --release --locked -p zapime-core -p zapime-sync }
Copy-Item 'target/release/zapime-account-data.exe' "$Stage/ZapIMEAccountData.exe" -Force
Checked { cmake --build target/windows-native --config Release }
$Versions = foreach ($Name in 'ZapIMEHost','ZapIMEHostBaseline') {
    $Path = Join-Path $Stage "$Name.exe"
    $Hash = (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
    Move-Item -LiteralPath $Path -Destination (Join-Path $Stage "ZapIMEHost-$Hash.exe") -Force
    $Hash
}
if ($Versions[0] -eq $Versions[1]) { throw 'Service builds must differ' }
[IO.File]::WriteAllText((Join-Path $PWD "$Stage/current.txt"), ($Versions -join "`n"), [Text.Encoding]::ASCII)
Copy-Item third_party "$Stage/third_party" -Recurse -Force
Copy-Item LICENSE "$Stage/LICENSE" -Force
Checked { python scripts/collect_rust_notices.py x86_64-pc-windows-msvc "$Stage/rust-licenses" }
Push-Location $Stage
try { Checked { ./ZapIMEWindowsTests.exe } } finally { Pop-Location }
& "$PSScriptRoot/build_windows_update.ps1" -Stage $Stage -AccountConfig $AccountConfig -BuiltinAccountServer $BuiltinAccountServer
Write-Output "Built Windows x64 TSF development DLL and two service builds; not signed or system-input accepted."
