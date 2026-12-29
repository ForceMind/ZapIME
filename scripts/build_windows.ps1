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
# These implementation libraries are resolved relative to the native XAML
# and compositor DLLs, not through CLR assembly probing.
$activated += @('marshal.dll','dwmcorei.dll','DwmSceneI.dll','DWriteCore.dll','Microsoft.DirectManipulation.dll',
    'Microsoft.InputStateManager.dll','Microsoft.Internal.FrameworkUdk.dll','Microsoft.UI.Composition.OSSupport.dll',
    'Microsoft.UI.Xaml.Internal.dll','Microsoft.ui.xaml.resources.19h1.dll','Microsoft.ui.xaml.resources.common.dll',
    'MRM.dll','Microsoft.WindowsAppRuntime.Insights.Resource.dll','WebView2Loader.dll')
foreach ($name in $activated) {
    Move-Item -LiteralPath "$publish\$name" -Destination "$Stage/$name" -Force
}
# MUI satellite files must follow their corresponding native SDK module.
foreach ($mui in (Get-ChildItem -LiteralPath $publish -Filter '*.mui' -Recurse -File)) {
    $name = $mui.FullName.Substring($publish.Length+1).Replace('\','/')
    if ($name -notmatch '^[A-Za-z0-9-]+/[A-Za-z0-9._-]+\.dll\.mui$') { throw "Unexpected satellite $name" }
    $path = Join-Path (Resolve-Path $Stage).Path $name
    [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($path))
    Move-Item -LiteralPath $mui.FullName -Destination $path -Force
    $activated += $name
}
# The managed runtime resolves the application map in AppContext.BaseDirectory.
# MSBuild's Publish target omits the merged WinUI theme map and compiled App.xaml.
$bin = Split-Path ((Get-ChildItem platforms/windows/fluent/bin -Filter ZapIME.Fluent.exe -Recurse -File | Select-Object -First 1).FullName)
$appPri = Join-Path $bin 'ZapIME.Fluent.pri'
$makepri = Join-Path $mt.Directory.FullName 'makepri.exe'
$index = Join-Path $PWD 'target\windows-native\index.xml'
Checked { & $makepri dump /if $appPri /of $index /dt detailed /o }
if (!(Select-String -Path $index -Quiet -SimpleMatch 'Microsoft.UI.Xaml/Themes/themeresources.xbf')) {
    throw 'The merged application resource map is missing the WinUI theme'
}
Copy-Item -LiteralPath $appPri -Destination "$publish\resources.pri" -Force
# WinUI's native ms-appx resolver uses the native image directory, while
# the managed MRT loader resolves against the CLR application base.
Copy-Item -LiteralPath $appPri -Destination "$Stage/resources.pri" -Force
$activated += "resources.pri"
[xml]$dump = Get-Content -Raw -LiteralPath $index
foreach ($resource in $dump.SelectNodes('//*[local-name()="NamedResource"]')) {
    if ($resource.uri -notmatch '/Files/(Microsoft\.UI\.Xaml/Themes/[A-Za-z0-9._-]+\.xbf)$') { continue }
    $name = $Matches[1]
    $value = $resource.SelectSingleNode('.//*[local-name()="Base64Value"]')
    if (!$value) {
        Write-Output $resource.OuterXml.Substring(0,[Math]::Min(280,$resource.OuterXml.Length))
        continue
    }
    $file = Join-Path (Resolve-Path $Stage).Path $name
    [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($file))
    [IO.File]::WriteAllBytes($file,[Convert]::FromBase64String($value.InnerText))
    Write-Output "WinUI theme $name"
    $activated += $name
}
[IO.File]::WriteAllLines("$PWD\target\windows-native\activated.txt", [string[]]$activated)
Checked { cmake -S platforms/windows -B target/windows-native -A x64 }
if ($env:GITHUB_ACTIONS -eq 'true' -and $env:RUNNER_ENVIRONMENT -eq 'github-hosted' -and
    $env:GITHUB_RUN_ID -match '^[0-9]+$' -and $env:GITHUB_RUN_ATTEMPT -match '^[0-9]+$') {
    Checked { cmake --build target/windows-native --config Release --target ZapIMEFluentProbe }
    Set-ManagerManifest "$Stage/ZapIMEFluentProbe.exe"
    $dumpbin = & $vswhere -latest -products '*' -find 'VC\Tools\MSVC\*\bin\Hostx64\x64\dumpbin.exe' | Select-Object -First 1
    foreach ($module in 'dcompi.dll','dwmcorei.dll','DwmSceneI.dll','marshal.dll') {
        & $dumpbin /nologo /dependents "$Stage/$module" | Where-Object {$_ -match '\.dll$' -and $_ -notmatch '(api-ms-|ext-ms-)'}
    }
    try {
        & "$Stage/ZapIMEFluentProbe.exe"
        if ($LASTEXITCODE) {
            $failure = $LASTEXITCODE
            $diagnostic = & "$Stage/ZapIMEFluentProbe.exe" --diagnose 2>&1
            $diagnostic | ForEach-Object { Write-Output "$_" }
            $offsets = foreach ($line in $diagnostic) {
                if ("$line" -match 'Probe frame Microsoft.UI.Xaml.dll\+([0-9a-f]+)') { "0x$($Matches[1])" }
            }
            if ($offsets -and (Get-Command llvm-symbolizer -ErrorAction SilentlyContinue)) {
                # Public symbols only, for the fixed Windows App SDK module.
                $bytes = [IO.File]::ReadAllBytes("$PWD/$Stage/Microsoft.UI.Xaml.dll")
                $ascii = [Text.Encoding]::ASCII.GetString($bytes)
                $start = $ascii.IndexOf("RSDS", [StringComparison]::Ordinal)
                while ($start -ge 0 -and $start+260 -lt $bytes.Length) {
                    $pdbName = $ascii.Substring($start+24,235).Split([char]0)[0]
                    if ($pdbName -match '(?:^|\\)(Microsoft\.UI\.Xaml\.pdb)$') {
                        $file = $Matches[1]
                        $guid = [Guid]::new([byte[]]$bytes[($start+4)..($start+19)]).ToString("N").ToUpperInvariant()
                        $age = [BitConverter]::ToUInt32($bytes,$start+20).ToString('X')
                        curl.exe --proto '=https' --proto-redir '=https' -fsSL --max-time 30 "https://msdl.microsoft.com/download/symbols/$file/$guid$age/$file" -o "$Stage/$file"
                        if (!$LASTEXITCODE) {
                            & llvm-symbolizer "--obj=$Stage/Microsoft.UI.Xaml.dll" --relative-address @offsets
                            Remove-Item -LiteralPath "$Stage/$file"
                        }
                        break
                    }
                    $start = $ascii.IndexOf("RSDS",$start+4,[StringComparison]::Ordinal)
                }
            }
            throw ("Fluent native probe failed 0x{0:X8}" -f $failure)
        }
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
