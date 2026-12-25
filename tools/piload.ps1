<#
.SYNOPSIS
Sends a kernel (or a new PiBoot) to PiBoot's load window over the Pi's USB
serial console, then shows the console. Windows PowerShell 5.1 or later.

.DESCRIPTION
  piload.ps1 [-Port COM12] [-Wait SECONDS] [-PiBoot] [-NoMonitor] FILE

FILE is a Mach-O kernel (build\mach_kernel.early) or, with -PiBoot, a PiBoot
image (build\kernel.img). The port defaults to the Pi's USB serial device
(USB ID 1209:0001). If a PiZXNU kernel is running, piload asks it to reset
("PZXR") and waits for PiBoot's load window. Protocol: boot/piboot/loader.c.
From WSL, run tools/piload, which calls this script.
#>
param(
    [Parameter(Mandatory = $true, Position = 0)][string]$File,
    [string]$Port = "",
    [int]$Baud = 115200,
    [int]$Wait = 30,            # seconds to wait for the port to appear
    [switch]$PiBoot,
    [switch]$NoMonitor,
    [string]$Status = ""        # seconds after sending: ask for thread reports (Ctrl-T)
)
$ErrorActionPreference = "Stop"

function Note($msg) { [Console]::Error.WriteLine("[piload] $msg") }

# The COM name is looked up once (WMI is slow) and then watched in the
# registry's list of serial ports, which changes as soon as the Pi drops off USB.
$script:portName = $Port
function Port-Present {
    return [System.IO.Ports.SerialPort]::GetPortNames() -contains $script:portName
}

function Find-PiPort {
    if ($script:portName) { if (Port-Present) { return $script:portName } else { return $null } }
    $dev = Get-CimInstance Win32_PnPEntity -Filter "DeviceID LIKE 'USB\\VID_1209&PID_0001%'" |
        Where-Object { $_.Name -match '\((COM\d+)\)' } | Select-Object -First 1
    if ($dev -and $dev.Name -match '\((COM\d+)\)') { $script:portName = $Matches[1]; return $script:portName }
    return $null
}

$script:sp = $null
$script:busyNoted = $false
function Open-Pi([double]$timeout) {
    $end = (Get-Date).AddSeconds($timeout)
    do {
        $name = Find-PiPort
        if ($name) {
            try {
                $p = New-Object System.IO.Ports.SerialPort $name, $Baud, ([System.IO.Ports.Parity]::None), 8, ([System.IO.Ports.StopBits]::One)
                $p.DtrEnable = $true      # PiBoot only talks to an opened port (DTR set)
                $p.RtsEnable = $true
                $p.ReadTimeout = 50
                $p.WriteTimeout = 5000
                $p.WriteBufferSize = 65536
                $p.Open()
                $script:sp = $p
                Start-Sleep -Milliseconds 300   # let the arrival's own events land
                Clear-DevEvents
                return $true
            } catch [System.UnauthorizedAccessException] {
                if (-not $script:busyNoted) {
                    Note "$name is open in another program; close that terminal (piload shows the console itself)"
                    $script:busyNoted = $true
                }
            } catch {
                if ($_.Exception.InnerException -is [System.UnauthorizedAccessException] -and -not $script:busyNoted) {
                    Note "$name is open in another program; close that terminal (piload shows the console itself)"
                    $script:busyNoted = $true
                }
            }
        }
        Start-Sleep -Milliseconds 200
    } while ((Get-Date) -lt $end)
    return $false
}

function Close-Pi {
    if ($script:sp) { try { $script:sp.Close() } catch { } ; $script:sp = $null }
}

$latin1 = [System.Text.Encoding]::GetEncoding(28591)
$script:lastCheck = Get-Date
# Device arrivals and removals anywhere on the system. Any of them while the
# port is open makes us reopen it, in case the Pi re-enumerated too quickly
# for the port list check to see it go.
$script:devEvents = $true
try {
    Register-CimIndicationEvent -ClassName Win32_DeviceChangeEvent -SourceIdentifier piload-dev -ErrorAction Stop
} catch { $script:devEvents = $false }
function Clear-DevEvents {
    if ($script:devEvents) { Get-Event -SourceIdentifier piload-dev -ErrorAction SilentlyContinue | Remove-Event }
}
$script:pending = ""

# Reads what is available; prints it (minus PZXL-READY lines); returns complete lines.
function Read-Pi([int]$ms) {
    $lines = @()
    $end = (Get-Date).AddMilliseconds($ms)
    do {
        # A vanished USB device does not always make the open handle fail.
        if (((Get-Date) - $script:lastCheck).TotalMilliseconds -gt 250) {
            $script:lastCheck = Get-Date
            if (-not (Port-Present)) { throw "port gone" }
            if ($script:devEvents -and (Get-Event -SourceIdentifier piload-dev -ErrorAction SilentlyContinue)) {
                Clear-DevEvents
                throw "device change"
            }
        }
        $n = $script:sp.BytesToRead
        if ($n -gt 0) {
            $buf = New-Object byte[] $n
            $got = $script:sp.Read($buf, 0, $n)
            $script:pending += $latin1.GetString($buf, 0, $got)
            while (($i = $script:pending.IndexOf("`n")) -ge 0) {
                $line = $script:pending.Substring(0, $i + 1)
                $script:pending = $script:pending.Substring($i + 1)
                $lines += $line.TrimEnd("`r", "`n")
                if (-not $line.StartsWith("PZXL-READY")) { [Console]::Out.Write($line) }
            }
            if ($lines.Count) { return $lines }
        } else {
            Start-Sleep -Milliseconds 10
        }
    } while ((Get-Date) -lt $end)
    return $lines
}

function Wait-Line([string[]]$prefixes, [double]$timeout) {
    $end = (Get-Date).AddSeconds($timeout)
    while ((Get-Date) -lt $end) {
        foreach ($l in (Read-Pi 100)) {
            foreach ($p in $prefixes) { if ($l.StartsWith($p)) { return $l } }
        }
    }
    return $null
}

# CRC-32 (IEEE), as zlib computes it.
function Get-Crc32([byte[]]$data) {
    $table = New-Object 'uint32[]' 256
    for ($i = 0; $i -lt 256; $i++) {
        $c = [uint32]$i
        for ($k = 0; $k -lt 8; $k++) {
            if ($c -band 1) { $c = [uint32](0xEDB88320 -bxor ($c -shr 1)) } else { $c = [uint32]($c -shr 1) }
        }
        $table[$i] = $c
    }
    $crc = [uint32]::MaxValue
    foreach ($b in $data) { $crc = [uint32]($table[($crc -bxor $b) -band 0xFF] -bxor ($crc -shr 8)) }
    return [uint32]($crc -bxor [uint32]::MaxValue)
}

$payload = [System.IO.File]::ReadAllBytes((Resolve-Path $File).ProviderPath)
if (-not $PiBoot -and -not ($payload[0] -eq 0xCE -and $payload[1] -eq 0xFA -and $payload[2] -eq 0xED -and $payload[3] -eq 0xFE)) {
    throw "$File is not a 32-bit Mach-O; use -PiBoot for a PiBoot image"
}
$type = if ($PiBoot) { 1 } else { 0 }
$crc = Get-Crc32 $payload
$hdr = New-Object byte[] 16
[System.Text.Encoding]::ASCII.GetBytes("PZXL").CopyTo($hdr, 0)
[BitConverter]::GetBytes([uint32]$type).CopyTo($hdr, 4)
[BitConverter]::GetBytes([uint32]$payload.Length).CopyTo($hdr, 8)
[BitConverter]::GetBytes([uint32]$crc).CopyTo($hdr, 12)

$name = Find-PiPort
Note ("waiting for " + $(if ($name) { $name } else { "the Pi's USB serial port (1209:0001)" }))
if (-not (Open-Pi $Wait)) { throw "no serial port appeared" }

$sent = $false; $resetSent = $false
$deadline = (Get-Date).AddSeconds(60)
while (-not $sent -and (Get-Date) -lt $deadline) {
    try {
        if (-not $script:sp) { if (-not (Open-Pi 1)) { continue } }
        $got = Wait-Line @("PZXL-READY") 1.5
        if (-not $got) {
            if (-not $resetSent) {
                Note "no load window; asking the running kernel to reset"
                $script:sp.Write("PZXR"); $resetSent = $true
                # Wait for the Pi to drop off USB, then let go of the old handle.
                $gone = (Get-Date).AddSeconds(3)
                while ((Port-Present) -and (Get-Date) -lt $gone) { try { $null = Read-Pi 100 } catch { break } }
                Close-Pi
                Note "waiting for PiBoot's load window"
            }
            continue
        }
        $script:sp.Write($hdr, 0, $hdr.Length)
        $got = Wait-Line @("PZXL-GO", "PZXL-NO") 5
        if (-not $got -or $got.StartsWith("PZXL-NO")) { Note "PiBoot refused the header: $got"; continue }
        $t0 = Get-Date
        for ($off = 0; $off -lt $payload.Length; $off += 4096) {
            $script:sp.Write($payload, $off, [Math]::Min(4096, $payload.Length - $off))
        }
        $got = Wait-Line @("PZXL-OK", "PZXL-BAD") (30 + $payload.Length / 5000)
        if ($got -eq "PZXL-OK") {
            $dt = [Math]::Max(((Get-Date) - $t0).TotalSeconds, 0.001)
            Note ("sent {0} bytes in {1:N1} s ({2:N0} KB/s)" -f $payload.Length, $dt, ($payload.Length / $dt / 1024))
            $sent = $true
        } else {
            Note "transfer failed: $got; retrying"
        }
    } catch {
        Close-Pi    # USB replug during a reset: reopen on the next pass
    }
}
if (-not $sent) { Close-Pi; throw "gave up after 60 s: is PiBoot with the loader on the SD card?" }
if ($NoMonitor) { Close-Pi; exit 0 }

# Console: print output, follow the port across USB re-enumeration, and send
# keys when this runs in a real console. Ctrl-C quits.
$keys = $true
try { $null = [Console]::KeyAvailable } catch { $keys = $false }
Note ($(if ($keys) { "console; Ctrl-C quits" } else { "console (output only: no keyboard here); Ctrl-C quits" }))
$statusAt = @($Status -split ',' | Where-Object { $_ } | ForEach-Object { [double]$_ })
$monitorStart = Get-Date
try {
    while ($true) {
        try {
            if (-not $script:sp) {
                if (-not (Open-Pi 0.5)) { continue }
                Note "port is back"
            }
            $null = Read-Pi 50
            if ($script:pending.Length) { [Console]::Out.Write($script:pending); $script:pending = "" }
            if ($statusAt.Count -and ((Get-Date) - $monitorStart).TotalSeconds -ge $statusAt[0]) {
                $statusAt = @($statusAt | Select-Object -Skip 1)
                $script:sp.Write([string][char]0x14)
            }
            while ($keys -and [Console]::KeyAvailable) {
                $k = [Console]::ReadKey($true)
                if ($k.KeyChar -ne [char]0) { $script:sp.Write([string]$k.KeyChar) }
            }
        } catch {
            Close-Pi
            Note "port went away (USB re-enumeration?); waiting"
        }
    }
} finally { Close-Pi }
