param(
    [string]$Destination = (Join-Path (Split-Path -Parent $PSScriptRoot) 'third_party\streamline')
)

$ErrorActionPreference = 'Stop'
$version = '2.14.16'
$sha256 = '32041E51DB0CAB709A271B72A352281B690C2ABBD669A827809401A5DD23956B'
$url = "https://github.com/NVIDIA-RTX/Streamline/releases/download/v$version/streamline-sdk-v$version.zip"
$temporaryDirectory = 'C:\temp\helengine-streamline'
$archivePath = Join-Path $temporaryDirectory 'streamline-sdk.zip'
$destinationPath = [System.IO.Path]::GetFullPath($Destination)

New-Item -ItemType Directory -Force -Path $temporaryDirectory | Out-Null
try {
    & curl.exe --location --fail --silent --show-error $url --output $archivePath
    if ($LASTEXITCODE -ne 0) { throw 'The official NVIDIA Streamline SDK download failed.' }
    if ((Get-FileHash -Algorithm SHA256 -LiteralPath $archivePath).Hash -ne $sha256) {
        throw 'The official NVIDIA Streamline SDK archive does not match its pinned SHA256.'
    }

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $archive = [System.IO.Compression.ZipFile]::OpenRead($archivePath)
    try {
        $requiredEntries = @(
            'license.txt',
            'bin/x64/sl.interposer.dll',
            'bin/x64/sl.common.dll',
            'bin/x64/sl.dlss.dll',
            'bin/x64/nvngx_dlss.dll',
            'bin/x64/nvngx_dlss.license.txt',
            'external/ngx-sdk/license.txt'
        )
        foreach ($name in $requiredEntries) {
            if ($null -eq $archive.GetEntry($name)) { throw "The pinned SDK is missing $name." }
        }
        foreach ($entry in $archive.Entries) {
            # Nsight Perf's separately licensed proprietary header is unrelated to Super Resolution.
            if (($entry.FullName -like 'include/*.h' -and $entry.FullName -ne 'include/sl_nvperf.h') -or $requiredEntries -contains $entry.FullName) {
                $target = [System.IO.Path]::GetFullPath((Join-Path $destinationPath $entry.FullName.Replace('/', '\')))
                if (-not $target.StartsWith($destinationPath + '\', [System.StringComparison]::OrdinalIgnoreCase)) {
                    throw 'An SDK entry escaped the dependency directory.'
                }
                New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
                [System.IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $target, $true)
            }
        }
    }
    finally { $archive.Dispose() }

    foreach ($name in @('sl.interposer.dll', 'sl.common.dll', 'sl.dlss.dll', 'nvngx_dlss.dll')) {
        $signature = Get-AuthenticodeSignature -LiteralPath (Join-Path $destinationPath "bin\x64\$name")
        if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Subject -notmatch 'NVIDIA Corporation') {
            throw "The NVIDIA signature on $name could not be verified: $($signature.Status)."
        }
    }
    Set-Content -LiteralPath (Join-Path $destinationPath 'VERSION') -Value "$version`n$sha256" -Encoding ASCII
    Write-Output "Verified official Streamline $version in $destinationPath (Super Resolution only)."
}
finally {
    if (Test-Path -LiteralPath $archivePath) { Remove-Item -LiteralPath $archivePath -Force }
    if ((Test-Path -LiteralPath $temporaryDirectory) -and @(Get-ChildItem -LiteralPath $temporaryDirectory -Force).Count -eq 0) {
        Remove-Item -LiteralPath $temporaryDirectory -Force
    }
}
