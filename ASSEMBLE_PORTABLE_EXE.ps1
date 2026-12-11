param(
    [string]$OutputPath,
    [switch]$Force
)

$ErrorActionPreference = 'Stop'
$packageRoot = $PSScriptRoot
if (-not (Test-Path -LiteralPath (Join-Path $packageRoot 'manifest.json'))) {
    $candidate = Join-Path (Split-Path -Parent $PSScriptRoot) 'portable_release\split_package'
    if (Test-Path -LiteralPath (Join-Path $candidate 'manifest.json')) {
        $packageRoot = $candidate
    }
}

$manifestPath = Join-Path $packageRoot 'manifest.json'
$logDir = Join-Path $packageRoot 'logs'
$stamp = Get-Date -Format 'yyyyMMdd_HHmmss_fff'
$logPath = Join-Path $logDir ('assemble_portable_exe_' + $stamp + '.log')
$temporaryOutput = $null

function Write-Log([string]$Message) {
    $line = (Get-Date -Format 'yyyy-MM-ddTHH:mm:ss.fffK') + ' ' + $Message
    Write-Output $line
    Add-Content -LiteralPath $logPath -Value $line -Encoding UTF8
}

try {
    $null = New-Item -ItemType Directory -Force -Path $logDir
    if (-not (Test-Path -LiteralPath $manifestPath -PathType Leaf)) {
        throw ('manifest.json is missing beside the volume files: ' + $manifestPath)
    }

    $manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
    if ($manifest.format_version -ne 1 -or $manifest.target_file -ne 'miner.exe') {
        throw 'Unsupported or invalid volume manifest.'
    }
    if (
        [string]$manifest.target_sha256 -notmatch '^[A-Fa-f0-9]{64}$' -or
        [long]$manifest.target_bytes -le 0 -or
        [int]$manifest.max_volume_bytes -le 0 -or
        [int]$manifest.max_volume_bytes -gt 24000000
    ) {
        throw 'The target hash, byte count, or maximum volume size is invalid.'
    }

    $volumes = @($manifest.volumes)
    if ($volumes.Count -lt 2 -or $volumes.Count -ne [int]$manifest.volume_count) {
        throw 'The volume list is incomplete or does not match volume_count.'
    }

    if ([string]::IsNullOrWhiteSpace($OutputPath)) {
        $OutputPath = Join-Path $packageRoot 'miner.exe'
    } elseif (-not [IO.Path]::IsPathRooted($OutputPath)) {
        $OutputPath = Join-Path $packageRoot $OutputPath
    }
    $OutputPath = [IO.Path]::GetFullPath($OutputPath)
    $outputDirectory = Split-Path -Parent $OutputPath
    $outputName = Split-Path -Leaf $OutputPath
    $null = New-Item -ItemType Directory -Force -Path $outputDirectory
    $temporaryOutput = Join-Path $outputDirectory ('.' + $outputName + '.assembling_' + [guid]::NewGuid().ToString('N'))

    Add-Type -AssemblyName System.IO.Compression
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $output = [IO.File]::Open($temporaryOutput, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
    try {
        $expectedIndex = 1
        foreach ($volume in $volumes) {
            if ([int]$volume.index -ne $expectedIndex) {
                throw ('Volume order/index mismatch; expected part ' + $expectedIndex + '.')
            }
            $volumeName = [string]$volume.file
            $entryName = [string]$volume.entry
            if (
                [IO.Path]::GetFileName($volumeName) -ne $volumeName -or
                [IO.Path]::GetFileName($entryName) -ne $entryName -or
                $volumeName -notmatch '^miner\.exe\.part\d{3}\.zip$' -or
                $entryName -ne ($volumeName -replace '\.zip$', '')
            ) {
                throw ('Unsafe or unexpected volume name in manifest: ' + $volumeName)
            }

            $volumePath = Join-Path $packageRoot $volumeName
            if (-not (Test-Path -LiteralPath $volumePath -PathType Leaf)) {
                throw ('Volume ' + $expectedIndex + ' is missing: ' + $volumeName)
            }
            $volumeInfo = Get-Item -LiteralPath $volumePath
            if ($volumeInfo.Length -gt [long]$manifest.max_volume_bytes -or $volumeInfo.Length -gt 25000000) {
                throw ('Volume exceeds the supported upload size: ' + $volumeName)
            }
            if ($volumeInfo.Length -ne [long]$volume.volume_bytes) {
                throw ('Compressed volume size mismatch: ' + $volumeName)
            }
            $actualVolumeHash = (Get-FileHash -LiteralPath $volumePath -Algorithm SHA256).Hash
            if ($actualVolumeHash -ne [string]$volume.volume_sha256) {
                throw ('Compressed volume SHA-256 mismatch: ' + $volumeName)
            }

            $archive = [IO.Compression.ZipFile]::OpenRead($volumePath)
            try {
                if ($archive.Entries.Count -ne 1) {
                    throw ('Expected exactly one chunk inside ' + $volumeName)
                }
                $entry = $archive.Entries[0]
                if ($entry.FullName -ne $entryName -or $entry.Length -ne [long]$volume.part_bytes) {
                    throw ('Chunk name or uncompressed size mismatch inside ' + $volumeName)
                }

                $partHash = [Security.Cryptography.SHA256]::Create()
                try {
                    $input = $entry.Open()
                    try {
                        $buffer = New-Object byte[] 1048576
                        $partBytesRead = [long]0
                        while (($read = $input.Read($buffer, 0, $buffer.Length)) -gt 0) {
                            $null = $partHash.TransformBlock($buffer, 0, $read, $buffer, 0)
                            $output.Write($buffer, 0, $read)
                            $partBytesRead += $read
                        }
                        [byte[]]$emptyBytes = @()
                        $null = $partHash.TransformFinalBlock($emptyBytes, 0, 0)
                    }
                    finally {
                        $input.Dispose()
                    }
                    $actualPartHash = [BitConverter]::ToString($partHash.Hash).Replace('-', '')
                }
                finally {
                    $partHash.Dispose()
                }
                if ($partBytesRead -ne [long]$volume.part_bytes -or $actualPartHash -ne [string]$volume.part_sha256) {
                    throw ('Chunk data integrity check failed for ' + $volumeName)
                }
            }
            finally {
                $archive.Dispose()
            }

            Write-Log ('Verified volume {0}/{1}: {2} bytes, SHA-256 {3}' -f $expectedIndex, $volumes.Count, $volumeName, $actualVolumeHash)
            $expectedIndex++
        }
    }
    finally {
        $output.Dispose()
    }

    $assembled = Get-Item -LiteralPath $temporaryOutput
    if ($assembled.Length -ne [long]$manifest.target_bytes) {
        throw ('Assembled executable size mismatch: expected ' + $manifest.target_bytes + ', got ' + $assembled.Length)
    }
    $actualTargetHash = (Get-FileHash -LiteralPath $temporaryOutput -Algorithm SHA256).Hash
    if ($actualTargetHash -ne [string]$manifest.target_sha256) {
        throw 'Final executable SHA-256 mismatch; the output was not installed.'
    }
    $signature = [IO.File]::OpenRead($temporaryOutput)
    try {
        $mz = New-Object byte[] 2
        if ($signature.Read($mz, 0, 2) -ne 2 -or $mz[0] -ne 0x4D -or $mz[1] -ne 0x5A) {
            throw 'The reconstructed file does not have a Windows executable header.'
        }
    }
    finally {
        $signature.Dispose()
    }

    if (Test-Path -LiteralPath $OutputPath -PathType Leaf) {
        $existingHash = (Get-FileHash -LiteralPath $OutputPath -Algorithm SHA256).Hash
        if ($existingHash -eq $actualTargetHash) {
            Remove-Item -LiteralPath $temporaryOutput -Force
            $temporaryOutput = $null
            Write-Log ('PASS: ' + $OutputPath + ' already matches the verified assembled executable.')
        } elseif (-not $Force) {
            throw ('Output exists and differs; preserve it and retry with -Force: ' + $OutputPath)
        } else {
            $backupPath = $OutputPath + '.backup_' + $stamp
            Copy-Item -LiteralPath $OutputPath -Destination $backupPath
            Move-Item -LiteralPath $temporaryOutput -Destination $OutputPath -Force
            $temporaryOutput = $null
            Write-Log ('Backed up previous output to: ' + $backupPath)
            Write-Log ('PASS: rebuilt ' + $OutputPath)
        }
    } else {
        Move-Item -LiteralPath $temporaryOutput -Destination $OutputPath
        $temporaryOutput = $null
        Write-Log ('PASS: rebuilt ' + $OutputPath)
    }

    $checksumPath = $OutputPath + '.sha256'
    $checksumText = $actualTargetHash + '  ' + $outputName + [Environment]::NewLine
    [IO.File]::WriteAllText($checksumPath, $checksumText, (New-Object System.Text.UTF8Encoding($false)))
    Write-Log ('Final SHA-256: ' + $actualTargetHash)
    Write-Log ('Checksum file: ' + $checksumPath)
    Write-Log ('Log file: ' + $logPath)
    exit 0
}
catch {
    try {
        Write-Log ('FAIL: ' + $_.Exception.Message)
        Write-Log ('No unverified output was installed. Log file: ' + $logPath)
    } catch {
        Write-Output ('FAIL: ' + $_.Exception.Message)
    }
    exit 1
}
finally {
    if ($temporaryOutput -and (Test-Path -LiteralPath $temporaryOutput)) {
        Remove-Item -LiteralPath $temporaryOutput -Force -ErrorAction SilentlyContinue
    }
}
