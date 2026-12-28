# The part of tools/install-sd that runs in Windows, which owns the card reader.
#   -Image FILE    erases a card and writes FILE to all of it, after asking
#   -Update FILE   replaces kernel.img on a card made that way
# To erase, it starts itself once more as administrator (-Write).
param([string]$Image, [string]$Update, [int]$Disk = -1,
      [switch]$Write, [long]$Size, [string]$Id, [string]$Report)
$ErrorActionPreference = 'Stop'
$GB = 1000000000

$code = @'
using System;
using System.ComponentModel;
using System.IO;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

public static class PiCard {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern SafeFileHandle CreateFile(string name, uint access, uint share,
        IntPtr security, uint disposition, uint flags, IntPtr template);
    const int Block = 1 << 20;

    // .NET opens no disks by name.
    static FileStream Open(string name) {
        SafeFileHandle h = CreateFile(name, 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero);
        if (h.IsInvalid) throw new Win32Exception(Marshal.GetLastWin32Error());
        return new FileStream(h, FileAccess.ReadWrite, Block);
    }
    static void Fill(Stream s, byte[] b) {
        for (int n = 0, got; n < b.Length; n += got)
            if ((got = s.Read(b, n, b.Length - n)) <= 0) throw new IOException("it ended too early");
    }
    static void Show(string what, long n, long all) {
        Console.Write("\r{0} {1}%  ", what, n * 100 / all);
    }
    // The first block has the partition table. It goes last, so that a card
    // that was left half written doesn't look like a good one.
    public static void Write(string image, string device) {
        byte[] a = new byte[Block], b = new byte[Block];
        using (FileStream from = File.OpenRead(image)) using (FileStream to = Open(device)) {
            long all = from.Length / Block;
            if (all == 0 || from.Length % Block != 0) throw new IOException("the image's size is odd");
            for (long n = 1; n <= all; n++) {
                from.Position = to.Position = n % all * Block;
                Fill(from, a);
                to.Write(a, 0, Block);
                if (n % 8 == 0 || n == all) Show("Writing", n, all);
            }
            to.Flush(true);
            Console.WriteLine();
            from.Position = to.Position = 0;
            for (long n = 1; n <= all; n++) {
                Fill(from, a);
                Fill(to, b);
                for (int i = 0; i < Block; i++)
                    if (a[i] != b[i]) throw new IOException("the card reads back differently at byte " + ((n - 1) * Block + i));
                if (n % 8 == 0 || n == all) Show("Checking", n, all);
            }
            Console.WriteLine();
        }
    }
}
'@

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
    $v = @(Get-Volumes $d | ForEach-Object { "$($_.DriveLetter): '$($_.FileSystemLabel)'" })
    "disk $($d.Number), $($d.FriendlyName), $([math]::Round($d.Size / $GB, 1)) GB, $(if ($v) { $v -join ', ' } else { 'no volumes Windows knows' })"
}
# The boot partition, if tools/install-sd made this card.
function Get-Boot($d) {
    Get-Volumes $d | Where-Object { $_.DriveLetter -and $_.FileSystemLabel -eq 'PIBOOT' -and
        (Test-Path "$($_.DriveLetter):\kernel.img") -and (Test-Path "$($_.DriveLetter):\bootcode.bin") } |
        Select-Object -First 1
}

function Write-Card {
    $d = Get-Cards | Where-Object { $_.Number -eq $Disk }
    if (-not $d -or $d.Size -ne $Size -or "$($d.UniqueId)" -ne $Id) { throw 'the card is not the one that was chosen' }
    if ((Get-Item -LiteralPath $Image).Length -gt $d.Size) { throw 'the card is too small' }
    if ($d.IsReadOnly) { throw 'the card is write-protected' }
    Add-Type -TypeDefinition $code
    "Writing to $(Show-Card $d). Leave this window open."
    if ($d.PartitionStyle -ne 'RAW') { Clear-Disk -Number $Disk -RemoveData -RemoveOEM -Confirm:$false }
    [PiCard]::Write($Image, "\\.\PhysicalDrive$Disk")
}

if ($Write) {
    try { Write-Card; exit 0 }
    catch { $_.Exception.GetBaseException().Message | Set-Content -LiteralPath $Report; exit 1 }
}

try {
    $cards = Get-Cards
    if ($Disk -ge 0) { $cards = @($cards | Where-Object { $_.Number -eq $Disk }) }
    elseif ($Update) { $cards = @($cards | Where-Object { Get-Boot $_ }) }
    if ($cards.Count -eq 0) {
        throw "no $(if ($Update) { 'PiZXNU ' })card found. Put it in the PC and run this again; what is built stays"
    }
    if ($cards.Count -gt 1) {
        $cards | ForEach-Object { "  $(Show-Card $_)" }
        throw 'more than one card: choose with --disk N'
    }
    $d = $cards[0]
    $boot = Get-Boot $d

    if ($Update) {
        if (-not $boot) { throw "disk $($d.Number) is no PiZXNU card" }
        $at = "$($boot.DriveLetter):\"
        "Updating the kernel on $(Show-Card $d)"
        $want = (Get-FileHash -LiteralPath $Update).Hash
        if ((Get-FileHash "${at}kernel.img").Hash -eq $want) { 'The card has this kernel already.'; exit 0 }
        # The old one stays until the new one is there and right.
        Copy-Item -LiteralPath $Update "${at}kernel.new" -Force
        Write-VolumeCache -DriveLetter $boot.DriveLetter
        if ((Get-FileHash "${at}kernel.new").Hash -ne $want) { throw 'the new kernel reads back differently; the old one is still in place' }
        if (Test-Path "${at}kernel.old") { Remove-Item "${at}kernel.old" }
        Rename-Item "${at}kernel.img" 'kernel.old'
        Rename-Item "${at}kernel.new" 'kernel.img'
        Write-VolumeCache -DriveLetter $boot.DriveLetter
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
    'Windows now asks for permission, and shows the progress in a window of its own.'
    $tell = [IO.Path]::GetTempFileName()
    try {
        $line = "-NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`" -Write -Image `"$Image`" -Disk $($d.Number) -Size $($d.Size) -Id `"$($d.UniqueId)`" -Report `"$tell`""
        $p = Start-Process "$PSHOME\powershell.exe" -Verb RunAs -ArgumentList $line -PassThru -Wait
        if ($p.ExitCode -ne 0) {
            $why = Get-Content -LiteralPath $tell
            throw "the card was not finished: $(if ($why) { $why } else { 'the window was closed' })"
        }
    } finally { Remove-Item -LiteralPath $tell }
    'Done: the card is written, and reads back right. Put it in the Pi.'
    'If Windows offers to format it, choose Cancel.'
    exit 0
} catch {
    [Console]::Error.WriteLine("install-sd: $($_.Exception.Message)")
    exit 1
}
