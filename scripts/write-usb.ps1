param(
    [int]$DiskNumber = 3,
    [string]$IsoPath = "G:\CustomOS-Research\artifacts\x86_64\linux-7.3.7-universal\zyreca-os-7.3.7-x86_64-desktop.iso",
    [switch]$Force
)

$ErrorActionPreference = "Stop"

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    Write-Error "Administrator privileges are required to write raw disk sectors. Please run PowerShell 'As Administrator' and retry."
    exit 1
}

if (-not (Test-Path -LiteralPath $IsoPath)) {
    Write-Error "ISO not found: $IsoPath"
    exit 1
}

$disk = Get-Disk -Number $DiskNumber -ErrorAction Stop
if ($disk.BusType -ne "USB" -or $disk.IsBoot -or $disk.IsSystem) {
    Write-Error "SAFETY BLOCK: Disk $DiskNumber ($($disk.FriendlyName), BusType=$($disk.BusType)) is NOT a non-system USB drive. Aborting."
    exit 1
}

$letters = (Get-Partition -DiskNumber $DiskNumber -ErrorAction SilentlyContinue | Where-Object { $_.DriveLetter } | ForEach-Object { "$($_.DriveLetter):" }) -join ", "
if (-not $letters) { $letters = "(no drive letter)" }

$isoInfo = Get-Item -LiteralPath $IsoPath
Write-Host ""
Write-Host "=== Target USB Drive ==="
Write-Host ("  Disk Number : {0}" -f $disk.Number)
Write-Host ("  Device Name : {0}" -f $disk.FriendlyName)
Write-Host ("  Bus Type    : {0}" -f $disk.BusType)
Write-Host ("  Size        : {0:N2} GB" -f ($disk.Size / 1GB))
Write-Host ("  Drive(s)    : {0}" -f $letters)
Write-Host ("  Source ISO  : {0} ({1:N2} MB)" -f $isoInfo.FullName, ($isoInfo.Length / 1MB))
Write-Host ""

if (-not $Force) {
    $confirm = Read-Host "ALL DATA on Disk $DiskNumber ($($disk.FriendlyName)) will be erased. Type FLASH to continue"
    if ($confirm -ne "FLASH") {
        Write-Host "Aborted."
        exit 0
    }
}

Write-Host "Clearing existing partitions on Disk $DiskNumber..."
Clear-Disk -Number $DiskNumber -RemoveData -RemoveOEM -Confirm:$false -ErrorAction SilentlyContinue
Start-Sleep -Seconds 2
Set-Disk -Number $DiskNumber -IsOffline $false -ErrorAction SilentlyContinue
Start-Sleep -Seconds 1

$rawPath = "\\.\PhysicalDrive$DiskNumber"
Write-Host "Writing hybrid BIOS+UEFI ISO image raw to $rawPath..."

$bufSize = 1048576 # 1 MiB sector-aligned buffer
$buffer = New-Object byte[] $bufSize

$inStream = [System.IO.File]::OpenRead($isoInfo.FullName)
$outStream = New-Object System.IO.FileStream(
    $rawPath,
    [System.IO.FileMode]::Open,
    [System.IO.FileAccess]::ReadWrite,
    [System.IO.FileShare]::ReadWrite,
    $bufSize,
    [System.IO.FileOptions]::WriteThrough
)

try {
    [long]$totalWritten = 0
    while (($read = $inStream.Read($buffer, 0, $bufSize)) -gt 0) {
        if ($read -lt $bufSize) {
            [Array]::Clear($buffer, $read, $bufSize - $read)
            # Round final write up to 512-byte sector alignment for raw disk handle
            $aligned = [int]([Math]::Ceiling($read / 512.0) * 512)
            $outStream.Write($buffer, 0, $aligned)
        } else {
            $outStream.Write($buffer, 0, $bufSize)
        }
        $totalWritten += $read
        $pct = [int](($totalWritten * 100) / $isoInfo.Length)
        Write-Progress -Activity "Flashing CustomOS Hybrid ISO to $rawPath" -Status "$pct% ($([Math]::Round($totalWritten/1MB,1)) / $([Math]::Round($isoInfo.Length/1MB,1)) MB)" -PercentComplete $pct
    }
    $outStream.Flush()

    # Verify first 1 MiB matches source ISO
    $inStream.Seek(0, [System.IO.SeekOrigin]::Begin) | Out-Null
    $outStream.Seek(0, [System.IO.SeekOrigin]::Begin) | Out-Null
    $srcHead = New-Object byte[] $bufSize
    $dstHead = New-Object byte[] $bufSize
    $null = $inStream.Read($srcHead, 0, $bufSize)
    $null = $outStream.Read($dstHead, 0, $bufSize)
    $sha = [System.Security.Cryptography.SHA256]::Create()
    $h1 = [BitConverter]::ToString($sha.ComputeHash($srcHead))
    $h2 = [BitConverter]::ToString($sha.ComputeHash($dstHead))
    if ($h1 -ne $h2) {
        throw "Verification mismatch on first 1 MiB ($h1 != $h2)!"
    }
    Write-Host "SUCCESS: Hybrid BIOS + UEFI ISO written and verified cleanly on Disk $DiskNumber!"
} finally {
    $inStream.Dispose()
    $outStream.Dispose()
}
