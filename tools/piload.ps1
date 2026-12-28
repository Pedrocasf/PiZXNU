<#
.SYNOPSIS
Sends a kernel (or a new PiBoot) to PiBoot's load window over the Pi's USB
serial console, then shows the console. Windows PowerShell 5.1 or later.

.DESCRIPTION
  piload.ps1 [-Port COM12] [-Wait SECONDS] [-PiBoot] [-NoMonitor] [-Touch] FILE
  piload.ps1 [-Port COM12] [-Touch] -Attach

FILE is a Mach-O kernel (build\mach_kernel.early) or, with -PiBoot, a PiBoot
image (build\kernel.img). The port defaults to the Pi's USB serial device
(USB ID 1209:0001). If a PiZXNU kernel is running, piload asks it to reset
("PZXR") and waits for PiBoot's load window. Protocol: boot/piboot/loader.c.
-Attach sends nothing and joins the kernel that is running. -Touch opens a
window with the iPod's screen: the mouse is a finger. It turns with apps in
landscape, or as its button "Turn" says.
With -Relay the console goes to and from tools/piload.py, which also shares
the computer's network with the Pi (tools/piload --net).
The Pi has no clock, so piload tells it the time (UTC) every 10 seconds.
From WSL, run tools/piload, which calls this script.
#>
param(
    [Parameter(Position = 0)][string]$File = "",
    [string]$Port = "",
    [int]$Baud = 115200,
    [int]$Wait = 30,            # seconds to wait for the port to appear
    [switch]$PiBoot,
    [switch]$NoMonitor,
    [string]$Status = "",       # seconds after sending: ask for thread reports (Ctrl-T)
    [string]$Send = "",         # SECONDS=HEX,...: bytes to send then (tools/pi_input.py)
    [switch]$Touch,
    [int]$Relay = 0,            # port of tools/piload.py --relay on this computer
    [string]$Secret = "",
    [switch]$Attach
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
$script:screen = $null     # the picture in the window of -Touch
$script:screenNext = Get-Date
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
                $p.ReadBufferSize = 262144
                $p.Open()
                $script:sp = $p
                if ($script:screen) { $script:screen.NeedAll = $true }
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
            if ($script:screen) { $buf = $script:screen.Filter($buf, $got); $got = $buf.Length }
            $script:pending += $latin1.GetString($buf, 0, $got)
            while (($i = $script:pending.IndexOf("`n")) -ge 0) {
                $line = $script:pending.Substring(0, $i + 1)
                $script:pending = $script:pending.Substring($i + 1)
                $lines += $line.TrimEnd("`r", "`n")
                if (-not $line.StartsWith("PZXL-READY")) { [Console]::Out.Write($line) }
            }
            if ($lines.Count) { return $lines }
        } else {
            [System.Threading.Thread]::Sleep($(if ($script:screen) { 1 } else { 10 }))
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

if ([bool]$File -eq [bool]$Attach) { throw "give a file, or -Attach" }
if (-not $Attach) {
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
}

$name = Find-PiPort
Note ("waiting for " + $(if ($name) { $name } else { "the Pi's USB serial port (1209:0001)" }))
if (-not (Open-Pi $Wait)) { throw "no serial port appeared" }

$sent = [bool]$Attach; $resetSent = $false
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
$sendAt = @($Send -split ',' | Where-Object { $_ })
$sendNext = 0

# The window: iOS's screen at 1.5 times its size. What the mouse
# does there goes into $touchOut, as commands for the kernel
# (xnu/pexpert/pexpert/arm/console_input.h).
$script:touchOut = New-Object System.Collections.Queue
$script:touchMove = $null
$script:form = $null
$script:turn = 0            # quarters clockwise that the picture is shown with
$script:turnMode = 0        # what the button last asked for, of these:
$turnModes = @(@("Turn: auto", "4"), @("Turn: off", "0"), @("Turn: right", "1"), @("Turn: left", "3"))
# The window for an upright picture, or a wide one.
function Set-Layout {
    if ($script:turn % 2) { $w = 720; $h = 480 } else { $w = 480; $h = 720 }
    $script:form.ClientSize = New-Object System.Drawing.Size $w, ($h + 50)
    $script:screen.Size = New-Object System.Drawing.Size $w, $h
    $each = [int]($w / $script:buttons.Count)
    for ($i = 0; $i -lt $script:buttons.Count; $i++) {
        $script:buttons[$i].SetBounds($i * $each, $h + 4, $each, 42)
    }
}
function Touch-Command($letter, $panel, $e) {
    $u = $e.X / $panel.ClientSize.Width; $v = $e.Y / $panel.ClientSize.Height
    # iOS's own screen always stands upright.
    switch ($script:turn) {
        1 { $u, $v = $v, (1 - $u) }
        2 { $u, $v = (1 - $u), (1 - $v) }
        3 { $u, $v = (1 - $v), $u }
    }
    $x = [Math]::Max(0, [Math]::Min(65535, [int](65536 * $u)))
    $y = [Math]::Max(0, [Math]::Min(65535, [int](65536 * $v)))
    return ("{0}{1}{2:x4}{3:x4}" -f [char]0x10, $letter, $x, $y)
}
# The keyboard: what is typed in the window, as the keys of the US keyboard that
# iOS takes it for, whatever the layout here. tools/pi_input.py does the same.
$keyPlain = "abcdefghijklmnopqrstuvwxyz1234567890`n`0`0`t -=[]\`0;'``,./"
$keyShifted = "ABCDEFGHIJKLMNOPQRSTUVWXYZ!@#$%^&*()`0`0`0`0`0_+{}|`0:`"~<>?"
$keyNames = @{ Return = 0x28; Escape = 0x29; Back = 0x2A; Tab = 0x2B; Delete = 0x4C
    Right = 0x4F; Left = 0x50; Down = 0x51; Up = 0x52 }
$keyAccents = @{ 0x301 = 'e'; 0x300 = '`'; 0x302 = 'i'; 0x303 = 'n'; 0x308 = 'u' }
$script:keyUsed = $false
function Key-Hit([int]$usage, [int[]]$modifiers = @()) {
    $script:keyUsed = $true
    $all = @($modifiers | ForEach-Object { "{0:x4}1" -f $_ }) + ("{0:x4}1" -f $usage) + ("{0:x4}0" -f $usage)
    for ($i = $modifiers.Length - 1; $i -ge 0; $i--) { $all += "{0:x4}0" -f $modifiers[$i] }
    return -join ($all | ForEach-Object { [char]0x10 + "h" + $_ })
}
function Key-Character([char]$c) {
    if ([int]$c -lt 32) { return "" }
    $at = $keyPlain.IndexOf($c)
    if ($at -ge 0) { return (Key-Hit (4 + $at)) }
    $at = $keyShifted.IndexOf($c)
    if ($at -ge 0) { return (Key-Hit (4 + $at) 0xE1) }
    if ([int]$c -eq 0xE7) { return (Key-Hit 6 0xE2) }
    if ([int]$c -eq 0xC7) { return (Key-Hit 6 0xE2, 0xE1) }
    $parts = ([string]$c).Normalize([System.Text.NormalizationForm]::FormD)
    if ($parts.Length -eq 2 -and $keyAccents.ContainsKey([int]$parts[1])) {
        return (Key-Hit (4 + $keyPlain.IndexOf($keyAccents[[int]$parts[1]])) 0xE2) + (Key-Character $parts[0])
    }
    return ""       # iOS's keyboard has no such key
}
# Keys that are no characters, and Ctrl with a letter, which is Command on iOS.
function Key-Special($e) {
    $name = [string]$e.KeyCode
    if ($e.Control -and -not $e.Alt -and $name -match '^[A-Z]$') {
        return (Key-Hit (4 + $keyPlain.IndexOf($name.ToLower())) 0xE3)
    }
    if ($e.Alt -or -not $keyNames.ContainsKey($name)) { return "" }
    $modifiers = @()
    if ($e.Shift) { $modifiers += 0xE1 }
    if ($e.Control) { $modifiers += 0xE3 }
    return (Key-Hit $keyNames[$name] $modifiers)
}

if ($Touch) {
    Add-Type -AssemblyName System.Windows.Forms, System.Drawing
    $script:form = New-Object System.Windows.Forms.Form
    $script:form.Text = "PiZXNU"
    $script:form.KeyPreview = $true
    $script:form.Add_KeyDown({ param($s, $e)
        $keys = Key-Special $e
        if ($keys) { $script:touchOut.Enqueue($keys); $e.Handled = $true; $e.SuppressKeyPress = $true } })
    $script:form.Add_KeyPress({ param($s, $e)
        $keys = Key-Character $e.KeyChar
        if ($keys) { $script:touchOut.Enqueue($keys) }
        $e.Handled = $true })
    $script:form.FormBorderStyle = "FixedSingle"
    $script:form.MaximizeBox = $false
    # The kernel sends its picture while it is asked for it every 2 seconds.
    Add-Type -ReferencedAssemblies System.Windows.Forms, System.Drawing -TypeDefinition `
        ([System.IO.File]::ReadAllText((Join-Path $PSScriptRoot 'pi_screen.cs')))
    $panel = $script:screen = New-Object PiScreen
    $panel.BackColor = [System.Drawing.Color]::FromArgb(32, 32, 36)
    $panel.Cursor = [System.Windows.Forms.Cursors]::Hand
    $panel.Add_MouseDown({ param($s, $e)
        if ($e.Button -eq "Left") { $script:touchOut.Enqueue((Touch-Command 't' $s $e)) } })
    $panel.Add_MouseMove({ param($s, $e)
        if ($e.Button -eq "Left") { $script:touchMove = Touch-Command 't' $s $e } })
    $panel.Add_MouseUp({ param($s, $e)
        if ($e.Button -eq "Left") { $script:touchMove = $null; $script:touchOut.Enqueue((Touch-Command 'u' $s $e)) } })
    $script:form.Controls.Add($panel)
    $script:buttons = @()
    foreach ($b in @(@("Home", "0040"), @("Power", "0030"), @("Volume -", "00ea"), @("Volume +", "00e9"), @($turnModes[0][0], ""))) {
        $button = New-Object System.Windows.Forms.Button
        $button.Text = $b[0]; $button.Tag = $b[1]
        if ($b[1]) {
            $button.Add_MouseDown({ param($s, $e) $script:touchOut.Enqueue([char]0x10 + "k" + $s.Tag + "1") })
            $button.Add_MouseUp({ param($s, $e) $script:touchOut.Enqueue([char]0x10 + "k" + $s.Tag + "0") })
        } else {
            $button.Add_Click({ param($s, $e)
                $script:turnMode = ($script:turnMode + 1) % $turnModes.Count
                $s.Text = $turnModes[$script:turnMode][0]
                $script:touchOut.Enqueue([char]0x10 + "r" + $turnModes[$script:turnMode][1]) })
        }
        # Or the window would keep the arrows, Tab and Enter to itself.
        $button.TabStop = $false
        $button.Add_PreviewKeyDown({ param($s, $e) $e.IsInputKey = $true })
        $script:form.Controls.Add($button)
        $script:buttons += $button
    }
    Set-Layout
    $script:form.Show()
    Note "touch window open, type there too; closing it quits"
}
# With -Relay this only moves bytes. What comes from the relay is in pieces, each
# with its length before it, that may not be broken up.
$script:bridge = $null
$script:bridgeIn = New-Object byte[] 1048576
$script:bridgeHave = 0
$script:serialIn = New-Object byte[] 65536
if ($Relay) {
    $tcp = New-Object System.Net.Sockets.TcpClient "127.0.0.1", $Relay
    $tcp.NoDelay = $true
    $script:bridge = $tcp.GetStream()
    $hello = [System.Text.Encoding]::ASCII.GetBytes($Secret)
    $script:bridge.Write($hello, 0, $hello.Length)
}

# Returns whether there was anything to do.
function Move-Relay {
    $busy = $false
    if (((Get-Date) - $script:lastCheck).TotalMilliseconds -gt 500) {
        $script:lastCheck = Get-Date
        if (-not (Port-Present)) { throw "port gone" }
        if ($script:devEvents -and (Get-Event -SourceIdentifier piload-dev -ErrorAction SilentlyContinue)) {
            Clear-DevEvents
            throw "device change"
        }
        if ($tcp.Client.Poll(0, "SelectRead") -and $tcp.Available -eq 0) { $script:bridgeGone = $true; return $true }
    }
    $n = [Math]::Min($script:sp.BytesToRead, $script:serialIn.Length)
    if ($n -gt 0) {
        $n = $script:sp.Read($script:serialIn, 0, $n)
        $bytes = $script:serialIn
        if ($script:screen) { $bytes = $script:screen.Filter($bytes, $n); $n = $bytes.Length }
        if ($n) { $script:bridge.Write($bytes, 0, $n) }
        $busy = $true
    }
    if ($tcp.Available -gt 0) {
        $script:bridgeHave += $script:bridge.Read($script:bridgeIn, $script:bridgeHave, $script:bridgeIn.Length - $script:bridgeHave)
        $busy = $true
        $at = 0
        while ($script:bridgeHave - $at -ge 4) {
            $size = [BitConverter]::ToInt32($script:bridgeIn, $at)
            if ($script:bridgeHave - $at - 4 -lt $size) { break }
            $script:sp.Write($script:bridgeIn, $at + 4, $size)
            $at += 4 + $size
        }
        $script:bridgeHave -= $at
        [Buffer]::BlockCopy($script:bridgeIn, $at, $script:bridgeIn, 0, $script:bridgeHave)
    }
    return $busy
}
$script:bridgeGone = $false
$monitorStart = Get-Date
$clockNext = $monitorStart
try {
    while ($true) {
        try {
            if (-not $script:sp) {
                if (-not (Open-Pi 0.5)) { continue }
                Note "port is back"
            }
            if ($script:bridge) {
                if (-not (Move-Relay)) { [System.Threading.Thread]::Sleep(1) }
                if ($script:bridgeGone) { break }
            } else { $null = Read-Pi $(if ($Touch -or $sendNext -lt $sendAt.Count) { 10 } else { 50 }) }
            if ($script:form) {
                [System.Windows.Forms.Application]::DoEvents()
                if (-not $script:form.Visible) {
                    # Unplug the keyboard, so that iOS shows its own again.
                    if ($script:keyUsed) { $script:sp.Write([char]0x10 + "h00000") }
                    $script:sp.Write([char]0x10 + "s00000000")
                    break
                }
                if ($script:screen.NeedAll -or (Get-Date) -ge $script:screenNext) {
                    $script:sp.Write([char]0x10 + $(if ($script:screen.NeedAll) { "s00000002" } else { "s00000001" }))
                    $script:screen.NeedAll = $false
                    $script:screenNext = (Get-Date).AddSeconds(2)
                }
                if ($script:screen.Turn -ne $script:turn) {
                    $script:turn = $script:screen.Turn
                    $script:touchMove = $null
                    Set-Layout
                }
                while ($script:touchOut.Count) { $script:sp.Write($script:touchOut.Dequeue()) }
                if ($script:touchMove) { $script:sp.Write($script:touchMove); $script:touchMove = $null }
            }
            if (-not $script:bridge -and (Get-Date) -ge $clockNext) {
                $clockNext = (Get-Date).AddSeconds(10)
                $script:sp.Write(("{0}c{1:x8}" -f [char]0x10, [DateTimeOffset]::UtcNow.AddSeconds(0.5).ToUnixTimeSeconds()))
            }
            if ($sendNext -lt $sendAt.Count) {
                $when, $hex = $sendAt[$sendNext] -split '='
                if (((Get-Date) - $monitorStart).TotalSeconds -ge [double]$when) {
                    $sendNext++
                    $script:sp.Write((-join ($hex -split '(..)' | Where-Object { $_ } | ForEach-Object { [char][Convert]::ToInt32($_, 16) })))
                }
            }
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
} finally { Close-Pi; if ($script:bridge) { $tcp.Close() }; if ($script:form) { $script:form.Dispose() } }
