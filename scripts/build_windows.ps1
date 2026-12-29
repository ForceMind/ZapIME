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
Checked { python scripts/fetch_resources.py --windows --stage "$Stage/EngineResources" }
Checked { python scripts/windows_first_frame.py "$Stage/EngineResources/msime-pinyin.db" "target/windows-native/FirstFrame.inc" }
Checked { cargo build --release --locked -p zapime-core -p zapime-sync }
Copy-Item 'target/release/zapime-account-data.exe' "$Stage/ZapIMEAccountData.exe" -Force
Checked { cmake -S platforms/windows -B target/windows-native -A x64 }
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
