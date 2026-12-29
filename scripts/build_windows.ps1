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
$activated = @()
foreach ($node in $source.SelectNodes('//*[local-name()="file"]')) {
    $name = $node.GetAttribute('name')
    if ($name -notmatch '^[A-Za-z0-9._-]+\.dll$') { throw "Unexpected runtime component $name" }
    $activated += $name
    if ($node.OuterXml.Contains("Microsoft.UI.Dispatching.DispatcherQueueController")) { Write-Output "WinRT dispatcher $name" }
    Write-Output "WinRT component $name"
}
Write-Output "WinRT registration count $($source.SelectNodes('//*[local-name()="activatableClass"]').Count)"
$kit = (Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows Kits\Installed Roots').KitsRoot10
$mt = Get-ChildItem "$kit\bin\10.*\x64\mt.exe" | Sort-Object FullName -Descending | Select-Object -First 1
if (!$mt) { throw 'Missing Windows SDK manifest tool' }
function Set-ManagerManifest([string]$Image) {
    $xml = "$PWD\target\windows-native\Settings.manifest"
    Checked { & $mt.FullName -nologo "-inputresource:$publish\ZapIME.Fluent.exe;#1" "-out:$xml" }
    Checked { & $mt.FullName -nologo -manifest $xml "-outputresource:$Image;#1" }
    $probe = [Text.Encoding]::UTF8.GetString([IO.File]::ReadAllBytes((Resolve-Path $Image).Path))
    if (!$probe.Contains("Microsoft.UI.Dispatching.DispatcherQueueController")) { throw 'Missing dispatcher registration in native manifest' }
}
foreach ($name in $activated) {
    Move-Item -LiteralPath "$publish\$name" -Destination "$Stage/$name" -Force
}
# WinUI resolves unpackaged ms-appx paths against the process, not hostfxr.
$bin = Split-Path ((Get-ChildItem platforms/windows/fluent/bin -Filter ZapIME.Fluent.exe -Recurse -File | Select-Object -First 1).FullName)
# Publish omits the project PRI and compiled App.xaml even though VS
# generated both. Unpackaged XAML uses a PRI named for the process image.
foreach ($required in 'ZapIME.Fluent.pri','App.xbf') {
    if (!(Test-Path -LiteralPath "$bin\$required" -PathType Leaf)) { throw "Missing XAML asset $required" }
}
$appPri = Join-Path $bin 'ZapIME.Fluent.pri'
$makepri = Join-Path $mt.Directory.FullName 'makepri.exe'
$index = Join-Path $PWD 'target\windows-native\index.xml'
Checked { & $makepri dump /if $appPri /of $index /o }
$theme = Select-String -Path $index -Pattern 'themeresources\.(xbf|xaml)' | Select-Object -First 2
Write-Output "App PRI bytes $((Get-Item $appPri).Length), theme matches $($theme.Count)"
$theme | ForEach-Object { Write-Output $_.Line.Trim().Substring(0,[Math]::Min(180,$_.Line.Trim().Length)) }
Copy-Item -LiteralPath $appPri -Destination "$publish\ZapIME.Fluent.pri" -Force
Copy-Item -LiteralPath $appPri -Destination "$publish\resources.pri" -Force
Copy-Item -LiteralPath "$bin\App.xbf" -Destination $Stage -Force
$activated += 'App.xbf'
$pri = Get-ChildItem -LiteralPath $publish -File -Filter '*.pri'
foreach ($asset in $pri) {
    if ($asset.Name -notmatch '^(resources|ZapIME\.Fluent|Microsoft\.[A-Za-z0-9._-]+)\.pri$') { throw "Unexpected PRI name $($asset.Name)" }
    Copy-Item -LiteralPath $asset.FullName -Destination "$Stage/$($asset.Name)" -Force
    $activated += $asset.Name
}
[IO.File]::WriteAllLines("$PWD\target\windows-native\activated.txt", [string[]]$activated)
Checked { cmake -S platforms/windows -B target/windows-native -A x64 }
if ($env:GITHUB_ACTIONS -eq 'true' -and $env:RUNNER_ENVIRONMENT -eq 'github-hosted' -and
    $env:GITHUB_RUN_ID -match '^[0-9]+$' -and $env:GITHUB_RUN_ATTEMPT -match '^[0-9]+$') {
    Checked { cmake --build target/windows-native --config Release --target ZapIMEFluentProbe }
    Set-ManagerManifest "$Stage/ZapIMEFluentProbe.exe"
    Copy-Item -LiteralPath $appPri -Destination "$Stage/ZapIMEFluentProbe.pri" -Force
    try {
        & "$Stage/ZapIMEFluentProbe.exe"
        if ($LASTEXITCODE) { throw ("Fluent native probe failed 0x{0:X8}" -f $LASTEXITCODE) }
    }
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
    Set-ManagerManifest $Path
    $Hash = (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
    Move-Item -LiteralPath $Path -Destination (Join-Path $Stage "ZapIMEHost-$Hash.exe") -Force
    Copy-Item -LiteralPath $appPri -Destination "$Stage/ZapIMEHost-$Hash.pri" -Force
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
