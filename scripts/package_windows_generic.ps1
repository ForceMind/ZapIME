# SPDX-License-Identifier: GPL-3.0-only
# Package only the files authorized by the development installer's payload.
$ErrorActionPreference = 'Stop'
$source = (Resolve-Path 'target/windows-native/Release').Path
$dest = (New-Item -ItemType Directory -Force target/s7-delivery).FullName
$tag = git rev-parse --short=7 HEAD
if ($tag -cnotmatch '^[a-f0-9]{7,40}$') { throw 'Invalid build id' }
$out = Join-Path $dest "ZapIME-S7-$tag-windows-x64.zip"
$files = @{}
foreach ($line in [IO.File]::ReadAllLines("$source\payload.txt")) {
    if ($line -cnotmatch '^([0-9a-f]{64})  ([^:\\]+)$') { throw 'Invalid manifest' }
    $name = $Matches[2]
    $digest = $Matches[1]
    if ($name -match '(^/|(^|/)\.\.?(/|$)|account-config.json)' -or $files.ContainsKey($name)) {
        throw "Unexpected payload path $name"
    }
    if ((Get-FileHash -LiteralPath "$source\$name").Hash -ne $digest) { throw "Invalid digest $name" }
    $files[$name] = $digest
}
$hosts = Get-Content "$source\current.txt" | ForEach-Object { "ZapIMEHost-$_.exe" }
foreach ($name in @('LICENSE','ZapIMEAccountData.exe','ZapIMETsf.dll','current.txt') + @($hosts)) {
    if (!$files.ContainsKey($name)) { throw "Missing payload $name" }
}
foreach ($name in 'ZapIMESetup.exe','payload.txt') {
    $files[$name] = (Get-FileHash -LiteralPath "$source\$name").Hash
}
$zip = [IO.Compression.ZipFile]::Open($out,'Create')
try {
    foreach ($name in ($files.Keys | Sort-Object)) {
        [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip,"$source\$name",$name)
    }
} finally { $zip.Dispose() }
$zip = [IO.Compression.ZipFile]::OpenRead($out)
try {
    if ($files.Count -ne $zip.Entries.Count) { throw 'Archive count mismatch' }
    foreach ($entry in $zip.Entries) {
        $stream = $entry.Open()
        try {
            if ((Get-FileHash -InputStream $stream).Hash -ne $files[$entry.FullName]) {
                throw "Archive mismatch $($entry.FullName)"
            }
        } finally { $stream.Dispose() }
    }
} finally { $zip.Dispose() }
Write-Host "Verified $($files.Count) installation files"
Get-FileHash -LiteralPath $out
