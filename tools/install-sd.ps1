# The part of tools/install-sd that runs in Windows, which owns the card reader.
#   -Image FILE    erases a card and writes FILE to all of it, after asking
#   -Update FILE   replaces kernel.img on a card made that way
#   -Grow FILE     makes the data partition of such a card fill it, and keeps a
#                  copy of the partition as it was in FILE
# To write to a whole disk, it starts itself once more as administrator (-Write).
param([string]$Image, [string]$Update, [string]$Grow, [int]$Disk = -1,
      [switch]$Write, [long]$Size, [string]$Id, [string]$Report)
$ErrorActionPreference = 'Stop'
$GB = 1000000000
$lent = $null

# Cards only: never the disk Windows is on, nor one too big to be a card.
function Get-Cards {
    @(Get-Disk | Where-Object {
        $_.BusType -in 'USB', 'SD', 'MMC' -and -not $_.IsBoot -and -not $_.IsSystem -and
        $_.Size -ge 1GB -and $_.Size -le 300 * $GB })
}
function Get-Volumes($d) {
    @(Get-Partition -DiskNumber $d.Number -ErrorAction SilentlyContinue |
        Get-Volume -ErrorAction SilentlyContinue)
}
function Show-Card($d) {
    $v = @(Get-Volumes $d | ForEach-Object { "$(if ($_.DriveLetter) { "$($_.DriveLetter): " })'$($_.FileSystemLabel)'" })
    "disk $($d.Number), $($d.FriendlyName), $([math]::Round($d.Size / $GB, 1)) GB, $(if ($v) { $v -join ', ' } else { 'no volumes Windows knows' })"
}
# The boot partition, if tools/install-sd made this card. Windows may have given
# it no drive letter.
function Get-Boot($d) {
    $kinds = @(Get-Partition -DiskNumber $d.Number -ErrorAction SilentlyContinue | ForEach-Object { $_.MbrType }) -join ' '
    if ($kinds -eq '12 175 175') {
        Get-Volumes $d | Where-Object { $_.FileSystemLabel -eq 'PIBOOT' } | Select-Object -First 1
    }
}

function Write-Card {
    $d = Get-Cards | Where-Object { $_.Number -eq $Disk }
    if (-not $d -or $d.Size -ne $Size -or "$($d.UniqueId)" -ne $Id) { throw 'the card is not the one that was chosen' }
    if ($d.IsReadOnly) { throw 'the card is write-protected' }
    Add-Type -Path "$PSScriptRoot\install-sd.cs"
    $device = "\\.\PhysicalDrive$Disk"
    "Writing to $(Show-Card $d). Leave this window open."
    if (-not $Grow) {
        if ((Get-Item -LiteralPath $Image).Length -gt $d.Size) { throw 'the card is too small' }
        if ($d.PartitionStyle -ne 'RAW') { Clear-Disk -Number $Disk -RemoveData -RemoveOEM -Confirm:$false }
        [PiCard]::Write($Image, $device)
    }
    [PiCard]::Grow($device, $d.Size, $Disk, $Grow) | Tee-Object -Variable said
    $said | Set-Content -LiteralPath $Report
}

# Does Write-Card as administrator, in a window of its own.
function Start-Write($d, $what) {
    'Windows now asks for permission, and shows the progress in a window of its own.'
    $tell = [IO.Path]::GetTempFileName()
    try {
        $line = "-NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`" -Write $what -Disk $($d.Number) -Size $($d.Size) -Id `"$($d.UniqueId)`" -Report `"$tell`""
        $p = Start-Process "$PSHOME\powershell.exe" -Verb RunAs -ArgumentList $line -PassThru -Wait
        $said = Get-Content -LiteralPath $tell
        if ($p.ExitCode -ne 0) { throw "the card was not finished: $(if ($said) { $said } else { 'the window was closed' })" }
        $said
    } finally { Remove-Item -LiteralPath $tell }
}

if ($Write) {
    try { Write-Card; exit 0 }
    catch { $_.Exception.GetBaseException().Message | Set-Content -LiteralPath $Report; exit 1 }
}

try {
    $cards = Get-Cards
    if ($Disk -ge 0) { $cards = @($cards | Where-Object { $_.Number -eq $Disk }) }
    elseif ($Update -or $Grow) { $cards = @($cards | Where-Object { Get-Boot $_ }) }
    if ($cards.Count -eq 0) {
        throw "no $(if ($Update -or $Grow) { 'PiZXNU ' })card found. Put it in the PC and run this again; what is built stays"
    }
    if ($cards.Count -gt 1) {
        $cards | ForEach-Object { "  $(Show-Card $_)" }
        throw 'more than one card: choose with --disk N'
    }
    $d = $cards[0]
    $boot = Get-Boot $d

    if (($Update -or $Grow) -and -not $boot) { throw "disk $($d.Number) is no PiZXNU card" }

    if ($Grow) {
        "Making the data partition fill $(Show-Card $d)"
        'Apps and data stay. A copy of the partition is saved on this PC first.'
        Start-Write $d "-Grow `"$Grow`""
        'Done. Eject the card in Windows, then put it in the Pi.'
        exit 0
    }

    if ($Update) {
        $letter = $boot.DriveLetter
        if (-not $letter) {
            Add-Type -Path "$PSScriptRoot\install-sd.cs"
            $letter = $lent = [PiCard]::Lend($boot.Path)
        }
        $at = "${letter}:\"
        "Updating the kernel on $(Show-Card $d)"
        $want = (Get-FileHash -LiteralPath $Update).Hash
        if ((Get-FileHash "${at}kernel.img").Hash -eq $want) { 'The card has this kernel already.'; exit 0 }
        # The old one stays until the new one is there and right.
        Copy-Item -LiteralPath $Update "${at}kernel.new" -Force
        $boot | Write-VolumeCache
        if ((Get-FileHash "${at}kernel.new").Hash -ne $want) { throw 'the new kernel reads back differently; the old one is still in place' }
        if (Test-Path "${at}kernel.old") { Remove-Item "${at}kernel.old" }
        Rename-Item "${at}kernel.img" 'kernel.old'
        Rename-Item "${at}kernel.new" 'kernel.img'
        $boot | Write-VolumeCache
        if ((Get-FileHash "${at}kernel.img").Hash -ne $want) { throw 'the kernel on the card is not right: rename kernel.old to kernel.img' }
        'Done. The kernel before it is still there, as kernel.old.'
        'Eject the card in Windows, then put it in the Pi.'
        exit 0
    }

    if ((Get-Item -LiteralPath $Image).Length -gt $d.Size) { throw 'the card is too small' }
    ''
    "This ERASES ALL of $(Show-Card $d)"
    if ($boot) {
        'This card has PiZXNU on it already: its apps, worlds and settings would be lost.'
        'To keep them, stop here and use: tools/install-sd --update'
    }
    if ((Read-Host 'Type ERASE to go on, or anything else to stop') -cne 'ERASE') { 'Stopped. Nothing was written.'; exit 1 }
    Start-Write $d "-Image `"$Image`""
    'Done: the card is written, and reads back right. Put it in the Pi.'
    'If Windows offers to format it, choose Cancel.'
    exit 0
} catch {
    [Console]::Error.WriteLine("install-sd: $($_.Exception.Message)")
    exit 1
} finally {
    if ($lent) { [PiCard]::Unlend($lent, $boot.Path) }
}
