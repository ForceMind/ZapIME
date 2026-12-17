# SPDX-License-Identifier: GPL-3.0-only
# Requires an independently verified Actions digest. Never replace the loaded TIP.
[CmdletBinding(DefaultParameterSetName='Update')]
param(
    [Parameter(Mandatory,ParameterSetName='Update')][string]$Archive,
    [Parameter(Mandatory,ParameterSetName='Update')][ValidatePattern('^[0-9a-fA-F]{64}$')][string]$Sha256,
    [Parameter(Mandatory,ParameterSetName='Rollback')][switch]$Rollback
)
$ErrorActionPreference = 'Stop'
$KeyPath = 'HKCU:\Software\Classes\CLSID\{D72EF286-C9D0-4AAE-B13A-18E84F59B765}\InprocServer32'
$Bridge = (Get-Item -LiteralPath $KeyPath).GetValue('')
$Directory = Split-Path -Parent $Bridge
$Pointer = Join-Path $Directory 'current.txt'
if ((Split-Path -Leaf $Bridge) -ine 'ZapIMETsf.dll' -or !(Test-Path -LiteralPath $Pointer -PathType Leaf)) {
    throw 'Install the service-capable bridge first.'
}
function Test-HostImage([string]$Digest) {
    if ($Digest -cnotmatch '^[a-f0-9]{64}$') { return $false }
    $File = Join-Path $Directory "ZapIMEHost-$Digest.exe"
    if (!(Test-Path -LiteralPath $File -PathType Leaf)) { return $false }
    return !((Get-Item -LiteralPath $File).Attributes -band [IO.FileAttributes]::ReparsePoint) -and
        (Get-FileHash -Algorithm SHA256 -LiteralPath $File).Hash -eq $Digest
}
$Lock = [IO.File]::Open((Join-Path $Directory 'update.lock'),'OpenOrCreate','ReadWrite','None')
try {
    $Original = [IO.File]::ReadAllText($Pointer)
    $Versions = $Original.Split([char]10)
    if ($Versions.Count -ne 2) { throw 'Invalid installed version list.' }
    $Previous = $Versions[0]
    if (!(Test-HostImage $Previous)) { $Previous = $Versions[1] }
    if (!(Test-HostImage $Previous)) { throw 'No known good service to retain.' }
    if ($Rollback) {
        $Next = $Versions[1]
    } else {
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        $Zip = [IO.File]::OpenRead((Resolve-Path -LiteralPath $Archive).Path)
        try {
            if ((Get-FileHash -InputStream $Zip -Algorithm SHA256).Hash -ne $Sha256) { throw 'Actions archive digest mismatch.' }
            $Zip.Position = 0
            $Bundle = [IO.Compression.ZipArchive]::new($Zip,[IO.Compression.ZipArchiveMode]::Read,$true)
            try {
                $Entry = $Bundle.GetEntry('current.txt')
                if (!$Entry -or $Entry.Length -gt 131) { throw 'Missing or invalid release metadata.' }
                $Reader = [IO.StreamReader]::new($Entry.Open())
                try { $Next = $Reader.ReadLine() } finally { $Reader.Dispose() }
                if ($Next -cnotmatch '^[a-f0-9]{64}$') { throw 'Invalid service ID.' }
                $Name = "ZapIMEHost-$Next.exe"
                $Image = $Bundle.GetEntry($Name)
                if (!$Image -or $Image.Length -gt 64MB) { throw 'Service image missing or too large.' }
                $Destination = Join-Path $Directory $Name
                if (!(Test-Path -LiteralPath $Destination)) {
                    $Stage = Join-Path $Directory ([IO.Path]::GetRandomFileName())
                    [IO.Compression.ZipFileExtensions]::ExtractToFile($Image,$Stage,$false)
                    if ((Get-FileHash -LiteralPath $Stage).Hash -ne $Next) { throw 'Service digest mismatch.' }
                    [IO.File]::Move($Stage,$Destination)
                }
            } finally { $Bundle.Dispose() }
        } finally { $Zip.Dispose() }
    }
    if (!(Test-HostImage $Next)) { throw 'Selected service failed verification.' }
    if ($Next -eq $Versions[0]) { Write-Output "Already selected $Next"; return }
    $NewPointer = Join-Path $Directory ([IO.Path]::GetRandomFileName())
    [IO.File]::WriteAllText($NewPointer,($Next + [char]10 + $Previous),[Text.Encoding]::ASCII)
    if ((Get-Item -LiteralPath $KeyPath).GetValue('') -ne $Bridge -or [IO.File]::ReadAllText($Pointer) -cne $Original) {
        throw 'Concurrent bridge or version update.'
    }
    [IO.File]::Replace($NewPointer,$Pointer,(Join-Path $Directory 'last-update.txt'))
    if ([IO.File]::ReadAllText($Pointer) -cne ($Next + [char]10 + $Previous)) { throw 'Release pointer readback failed.' }
    Write-Output "Selected $Next. Switch away and back to reconnect."
} finally { $Lock.Dispose() }
