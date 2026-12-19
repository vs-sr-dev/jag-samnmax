# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan.  See LICENSE.
# The oracle: ScummVM's own opcode trace of the game, for tools/trace_cmp.py.
#
#   powershell -File tools\oracle_scummvm.ps1 [-Secs 90] [-Tag boot] [-GameDir MI_1] [-GameId monkey] [-Extra VGA] [-Seed 1234] [-Shots "12,24"] [-Music adlib] [-BootParam 1] [-Clicks "8:240,120;20:60,110"] [-Keys "12:13;16:49"] [-CopyProtection] [-Offscreen] [-Pixels]
#
# Writes build\oracle\<Tag>.out (ScummVM's stdout: the trace) and optional window shots.
# ScummVM runs with its OWN config file, build\oracle\<Tag>.ini (the user's configuration is never
# touched): enhancements off, copy protection skipped (as the game's later releases did),
# music_driver=null, --random-seed, and debug level 11.  Two facts found the hard way:
#   - the channel switch (--debugflags) does not take effect from the command line; level 11
#     turns every channel on, and trace_cmp.py filters the lines;
#   - ScummVM must be CLOSED, not killed, or its buffered stdout is lost.
# -Music adlib plays the music (VAR_SOUNDCARD 3, as in the port) through ScummVM's iMUSE, not
# the original driver the port uses (csrc/scumm/player_ad.c), and on real time: compare the
# ORDER of events then, not the lines.
# The music volume is 255, not ScummVM's default 192: the original interpreters (MI1, FOA)
# have no volume control, and iMUSE folds the volume into the OPL registers it writes.
# -ScummVM <SCUMMVM_DBG>\scummvm.exe (the path in local.ini): the oracle build (tools/scummvm_oracle.patch,
# built with -DDEBUG_ADLIB) that also prints every OPL write and every iMUSE call, stamped
# with the count of OPL timer callbacks ("OPL cb reg val", "IMUSE cb ...").
# -CopyProtection: the Dial-A-Pirate wheel runs (copy_protection=true; scumm_pc --copyprot 1):
# with -BootParam 0 the game starts with it, then the intro.
# -BootParam 1 (any non-zero value): MI1's boot script skips the intro and starts the game in
# room 38, the lookout; with music_driver=null that path is deterministic, line for line.
# -Indy4Answer T (FOA, with -CopyProtection and a key that stops the spinning stones, e.g.
# -Keys "8:13"): at T s the answer is read from ScummVM's log, which it flushes line by line
# (the stones' targets writeVar(211..213), their positions writeVar(244..246): room 81's
# scripts 209, 205, 206), and the clicks go in, one every 0.8 s: on the sun ring (Var 244 - 1),
# the moon ring (245 - 1), the volcano ring (246 - 2), then the spindle.  The screen is mouse
# only: script 204 maps the cursor to a zone (Var 209), and a key acts as a click there.
# A debug level makes ScummVM set VAR_DEBUGMODE = 1 (_debugMode = gDebugLevel > 0), which the
# boot script reads: compare with scumm_pc --debugmode 1 --soundcard 0.
# -InputFile F -Rounds N (the oracle build, -ScummVM <SCUMMVM_DBG>, with -Offscreen: the PC stays
# free): the input comes from F round by round, not from the real mouse (scumm_pc --events-out
# writes F from any input file, a pad's keypad keys as the verbs' keys), and ScummVM quits
# itself after N rounds; its output then has "sc ROUND crc" and "pal ROUND crc" after each
# round, as scumm_pc --sccrc --palcrc (tools/scummvm_oracle.patch, oracle_input /
# oracle_rounds in the ini).  The saves and Indy4's IQ file go to an empty build\oracle\<Tag>_saves,
# as scumm_pc starts without them.  -Secs is then only a limit.  No autosave (autosave_period=0):
# ScummVM's periodic save held the game for a moment while the music played on, and a script
# that waits for a beat (Indy4's script 160, a getParam(7) loop) then ran a different number of
# rounds (session 5).  The music is still real time against the rounds: compare beats with care.  -Dump "R1,R2": those rounds'
# screens (after the round, as the "sc" hash) as build\oracle\<Tag>_saves\scRRRRR.ppm (RGB
# from the palette; scumm_pc --ppm writes the same).  -Acts: "act ROUND ..." lines, the room's
# actors after each round (position, scale, frame, animation progress, the limbs' curpos), as
# scumm_pc --acts, and "z ROUND crc" when the z-plane buffer changed, as scumm_pc --zcrc.
param(
    [int]$Secs = 90,
    [string]$Tag = "boot",
    [string]$GameDir = "MI_1",
    [string]$GameId = "monkey",     # ScummVM's gameid: monkey (MI1), atlantis (FOA)
    [string]$Extra = "VGA",         # ScummVM's variant: VGA (MI1 floppy), Floppy (FOA floppy)
    [int]$Seed = 1234,
    [string]$Shots = "",
    [string]$Music = "null",
    [int]$BootParam = 0,
    [string]$ScummVM = "",          # default: SCUMMVM_EXE in local.ini, else scummvm.exe
    [string]$Clicks = "",
    [string]$Keys = "",
    [switch]$CopyProtection,
    [string]$Burst = "",
    [switch]$Offscreen,
    [switch]$Pixels,
    [double]$Indy4Answer = 0,
    [string]$InputFile = "",
    [int]$Rounds = 0,
    [string]$Dump = "",
    [switch]$Acts,
    [int]$Enhancements = 0,         # ScummVM's enhancements bits; Sam & Max: 1 (game-breaking fixes only)
    [int]$DebugLevel = 11,
    [switch]$Heap,                  # oracle_heap: the resource heap round by round (tools/scummvm_snm.patch)
    [int]$HeapMax = 0,              # oracle_heap_max: ScummVM's expiry threshold in bytes (0: its own, 550000)
    [int]$HeapMin = 0,              # oracle_heap_min (0: HeapMax * 8 / 11, as 400000 / 550000)
    [string]$SaveDir = "",          # saves to start from, COPIED into build\oracle\<Tag>_saves
    [int]$LoadSlot = -1,            # --save-slot: load that save instead of booting
    [switch]$SpeechMute,            # speech_mute: talk ends by the text's timer, not the voice (repeatable runs)
    [switch]$ImuseRounds,           # oracle_imuse_rounds: the music's timer by the rounds (scumm_pc's advance_audio)
    [switch]$SpeechRounds           # oracle_speech_rounds: the voice on, its time by the rounds and its length
                                    # from the VOC header (session 9; scumm_pc and the Jaguar alike)
)
$ErrorActionPreference = "Stop"
function Get-Local($key, $default) {
    $v = [Environment]::GetEnvironmentVariable($key)
    if ($v) { return $v }
    $ini = Join-Path (Split-Path -Parent (Split-Path -Parent $PSCommandPath)) "local.ini"
    if (Test-Path $ini) {
        foreach ($l in Get-Content $ini) {
            if ($l -match "^\s*$key\s*=\s*(.*)$") { return $Matches[1].Trim() }
        }
    }
    return $default
}
if (-not $ScummVM) { $ScummVM = Get-Local "SCUMMVM_EXE" "scummvm.exe" }
$repo = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$dir = Join-Path $repo "build\oracle"
New-Item -ItemType Directory -Force $dir | Out-Null
if ([System.IO.Path]::IsPathRooted($GameDir)) { $game = (Resolve-Path -LiteralPath $GameDir).Path }
else { $game = (Resolve-Path (Join-Path $repo $GameDir)).Path }
# -Pixels: the window shows exactly the game's 320x200 pixels, so a shot is the screen ScummVM
# drew, pixel for pixel, for tools/shot_cmp.py: OpenGL (the CLUT8 screen goes out as RGBA8888,
# the palette's bytes exact), the 1x "normal" scaler, stretch mode "center" (one game pixel, one
# window pixel, centred), no aspect correction, no filtering, a window asked at 320x200.
# Not the SDL surface: its hardware screen is 16-bit (SDL_SetVideoMode(..., 16, ...)), and RGB565
# loses the palette's low bits.  Without -Pixels: OpenGL with aspect correction, shown at 4:3.
if ($CopyProtection) { $cp = "true" } else { $cp = "false" }
$oracleKeys = ""
if ($InputFile -or $Rounds -or $SaveDir) {
    $saves = Join-Path $dir "$($Tag)_saves"
    if (Test-Path $saves) { Remove-Item -Recurse -Force $saves }
    New-Item -ItemType Directory -Force $saves | Out-Null
    # the saves are copied: the folder they come from (the user's game) is never written
    # (and renamed: ScummVM names a save after its target, here "oracle": samnmax.s01 -> oracle.s01)
    if ($SaveDir) {
        Get-ChildItem -LiteralPath $SaveDir -File | ForEach-Object {
            Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $saves ("oracle" + $_.Extension))
        }
    }
    $oracleKeys = "savepath=$saves`r`noracle_rounds=$Rounds"
    if ($InputFile) { $oracleKeys += "`r`noracle_input=" + (Resolve-Path $InputFile).Path }
    if ($Dump) { $oracleKeys += "`r`noracle_dump=$Dump" }
    if ($Acts) { $oracleKeys += "`r`noracle_acts=true`r`noracle_z=true" }
}
if ($Heap) { $oracleKeys += "`r`noracle_heap=true" }
if ($SpeechMute) { $oracleKeys += "`r`nspeech_mute=true" }
if ($ImuseRounds) { $oracleKeys += "`r`noracle_imuse_rounds=true" }
if ($SpeechRounds) { $oracleKeys += "`r`noracle_speech_rounds=true" }
if ($HeapMax) { $oracleKeys += "`r`noracle_heap_max=$HeapMax" }
if ($HeapMin) { $oracleKeys += "`r`noracle_heap_min=$HeapMin" }
if ($Pixels) {
    $gfx = "gfx_mode=opengl`r`nscaler=normal`r`nscale_factor=1`r`nstretch_mode=center`r`naspect_ratio=false`r`nfiltering=false`r`nlast_window_width=320`r`nlast_window_height=200"
} else {
    $gfx = "gfx_mode=opengl"
}
@"
[scummvm]
$gfx
fullscreen=false
enable_enhancements=false
enhancements=$Enhancements
copy_protection=$cp
music_driver=$Music
music_volume=255
subtitles=true
updates_check=0
autosave_period=0

[oracle]
engineid=scumm
gameid=$GameId
extra=$Extra
description=oracle
path=$game
enhancements=$Enhancements
copy_protection=$cp
$oracleKeys
"@ | Set-Content -Encoding ascii (Join-Path $dir "$Tag.ini")

Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName System.Windows.Forms
Add-Type @"
using System;
using System.Runtime.InteropServices;
public class OraclePW {
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out R r);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, uint d, IntPtr e);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref P p);
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint f, IntPtr e);
    [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint type);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out R r);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint f);
    public struct P { public int X, Y; }
    public struct R { public int L, T, Rt, B; }
}
"@
$out = Join-Path $dir "$Tag.out"
$args = @("--config=`"$dir\$Tag.ini`"", "--logfile=`"$dir\$Tag.log`"", "--random-seed=$Seed",
          "--debuglevel=$DebugLevel", "--boot-param=$BootParam", "--no-console")
if ($LoadSlot -ge 0) { $args += "--save-slot=$LoadSlot" }
$args += "oracle"
# The game reads the mouse (VAR_VIRT_MOUSE_X/Y, findObject under it), and SDL hands ScummVM
# the Windows cursor whenever it lies over the window.  So the cursor is pinned, as soon as the
# window exists and again every wait step, on game pixel (104, 56): ScummVM's start position,
# which scumm_pc keeps.  The picture is 320x200 shown at 4:3 (aspect correction; 320x200 as it
# is with -Pixels), centred in the client area.  Do not touch the mouse while the oracle runs.
$script:pinX = 104; $script:pinY = 56
if ($Pixels) { $script:aspH = 200 } else { $script:aspH = 240 }
function Pin-Cursor($proc) {
    $proc.Refresh(); $h = $proc.MainWindowHandle
    if ($h -eq [IntPtr]::Zero) { return }
    $r = New-Object OraclePW+R; [void][OraclePW]::GetClientRect($h, [ref]$r)
    if ($r.Rt -le 0 -or $r.B -le 0) { return }
    $scale = [Math]::Min($r.Rt / 320.0, $r.B / $script:aspH)
    if ($Pixels) { $scale = 1.0 }
    $ox = ($r.Rt - 320 * $scale) / 2; $oy = ($r.B - $script:aspH * $scale) / 2
    $pt = New-Object OraclePW+P
    # Floor, not [int]: PowerShell's [int] rounds half to even, so the middle of an odd pixel
    # (y + 0.5 at scale 1) landed on the next one.
    $pt.X = [int][Math]::Floor($ox + ($script:pinX + 0.5) * $scale)
    $pt.Y = [int][Math]::Floor($oy + ($script:pinY + 0.5) * ($script:aspH / 200.0) * $scale)
    [void][OraclePW]::ClientToScreen($h, [ref]$pt)
    [void][OraclePW]::SetCursorPos($pt.X, $pt.Y)
}
# The cursor starts parked off the window (right of it, half-way down; not in a corner, which
# Windows 11 uses for "show desktop"), and stays there until the first click: SDL sends no
# motion while it is off the window, so ScummVM keeps its start position (104, 56), as
# scumm_pc does.  Pinning from the start loses a race: the first frames run before the window
# can be found.
$vs = [System.Windows.Forms.SystemInformation]::VirtualScreen
if ($Offscreen -and ($Clicks -or $Keys -or $Burst -or $Shots)) { throw "-Offscreen is for runs without input or shots" }
# Also with -Offscreen: the window first appears centred, and if it appears under the cursor,
# moving it away makes SDL clamp the mouse to the window's edge (room 85 read x = 319).
[void][OraclePW]::SetCursorPos($vs.Right - 100, [int](($vs.Top + $vs.Bottom) / 2))
$script:pinning = $false
# -Offscreen (runs without input only): the window is moved under the taskbar as soon as it
# exists, and again whenever ScummVM recreates or moves it, so the real cursor can never be
# over it: after the jump at the start the mouse is free for whoever sits at the PC, and
# several runs can go at once.
# Not wholly off the desktop: a window no monitor shows blocks ScummVM before the game starts
# (the swap waits).  Clicks cannot be posted instead: SDL2 answers a posted WM_MOUSEMOVE with
# TrackMouseEvent, Windows replies WM_MOUSELEAVE at once (the real cursor is elsewhere), and
# SDL then moves the mouse to the real cursor clamped to the window's edge, in the same frame.
$prim = [System.Windows.Forms.Screen]::PrimaryScreen
$script:hideX = $prim.Bounds.Left + 200; $script:hideY = $prim.WorkingArea.Bottom + 4
function Hide-Window($proc) {
    $proc.Refresh(); $h = $proc.MainWindowHandle
    if ($h -eq [IntPtr]::Zero) { return }
    $r = New-Object OraclePW+R; [void][OraclePW]::GetWindowRect($h, [ref]$r)
    if ($r.L -ne $script:hideX -or $r.T -ne $script:hideY) {
        # SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE
        [void][OraclePW]::SetWindowPos($h, [IntPtr]::Zero, $script:hideX, $script:hideY, 0, 0, 0x15)
    }
}
$p = Start-Process -FilePath $ScummVM -ArgumentList $args -PassThru `
        -RedirectStandardOutput $out -RedirectStandardError (Join-Path $dir "$Tag.err")
$start = Get-Date
# -Clicks "T:x,y;...": at T seconds the pinned cursor moves to game pixel (x, y); 0.4 s later the
# left button goes down, 0.1 s after that up.  Real input lands on whatever frame it lands on:
# scumm_pc --input replays it at frames found by matching the traces (docs/todo.md).
$script:clickList = @()
if ($Clicks) {
    foreach ($c in $Clicks.Split(";")) {
        $t, $xy = $c.Split(":"); $x, $y = $xy.Split(",")
        $script:clickList += ,@([double]$t, [int]$x, [int]$y)
    }
}
$script:ci = 0; $script:phase = 0
# -Keys "T:A;...": at T seconds the key whose ASCII is A (decimal) goes down, 0.1 s later up,
# as a real keyboard (keybd_event: ScummVM's window must be the foreground one, as for the
# clicks; it is brought there first).  Digits, letters, Return 13, Backspace 8, ESC 27,
# '.' 46, space 32; 1-26 are Ctrl + the letter (23: Ctrl-W), 1001-1026 Ctrl + Alt + the letter
# (1004: ScummVM's debugger, whose commands are typed as keys too).  scumm_pc replays it as "FRAME
# key A" (input_fit.py finds the frames).
$script:keyList = @()
if ($Keys) {
    foreach ($k in $Keys.Split(";")) {
        $t, $a = $k.Split(":")
        $script:keyList += ,@([double]$t, [int]$a)
    }
}
$script:ki = 0; $script:kphase = 0
function Key-Vk($a) {
    if ($a -eq 46) { return 0xBE }               # VK_OEM_PERIOD
    if ($a -ge 97 -and $a -le 122) { return $a - 32 }
    if ($a -ge 1 -and $a -le 26) { return $a + 64 }  # with Ctrl held
    if ($a -ge 1001 -and $a -le 1026) { return $a - 1000 + 64 }  # with Ctrl and Alt held
    return $a                                    # digits, upper case, 8, 9, 13, 27, 32
}
$script:answered = $false
$script:answerAt = $Indy4Answer; $script:answerNext = $Indy4Answer
function Answer-Indy4($now) {
    $script:answered = $true
    $v = @{}
    # ScummVM holds the log open for writing: read it sharing write access
    $fs = New-Object System.IO.FileStream((Join-Path $dir "$Tag.log"), [System.IO.FileMode]::Open,
        [System.IO.FileAccess]::Read, [System.IO.FileShare]::ReadWrite)
    $rd = New-Object System.IO.StreamReader($fs)
    while (($line = $rd.ReadLine()) -ne $null) {
        if ($line -match 'writeVar\((21[123]|24[456]), (-?\d+)\)') { $v[[int]$Matches[1]] = [int]$Matches[2] }
    }
    $rd.Close()
    foreach ($n in 211, 212, 213, 244, 245, 246) {
        if (-not $v.ContainsKey($n)) {
            if ($now -gt $script:answerAt + 20) { Write-Host "Indy4Answer: Var[$n] never came"; return }
            $script:answered = $false; $script:answerNext = $now + 0.5; return    # try again
        }
    }
    $n1 = (($v[244] - $v[211]) % 8 + 8) % 8
    $n2 = (($v[245] - $v[212]) % 8 + 8) % 8
    $d3 = (($v[246] - $v[213]) % 8 + 8) % 8
    if ($d3 % 2) { Write-Host "Indy4Answer: the volcano ring cannot reach $($v[213]) from $($v[246])"; return }
    $n3 = $d3 / 2
    Write-Host ("Indy4Answer: targets {0} {1} {2}, stones {3} {4} {5}: keys 1 x{6}, 2 x{7}, 3 x{8}, then 4" -f $v[211], $v[212], $v[213], $v[244], $v[245], $v[246], $n1, $n2, $n3)
    # clicks on the zones of script 204's map (string 35: 13 cells of 16 x 10 from (53, 21)):
    # sun ring, moon ring, volcano ring, spindle
    $t = $now + 0.3
    foreach ($z in @(@(141, 176, $n1), @(157, 146, $n2), @(125, 96, $n3))) {
        for ($i = 0; $i -lt $z[2]; $i++) { $script:clickList += ,@($t, $z[0], $z[1]); $t += 0.8 }
    }
    $script:clickList += ,@($t, 157, 76)
}
function Step-Once {
    $now = ((Get-Date) - $start).TotalSeconds
    if ($Indy4Answer -gt 0 -and -not $script:answered -and $now -ge $script:answerNext) { Answer-Indy4 $now }
    if ($script:ki -lt $script:keyList.Count) {
        $k = $script:keyList[$script:ki]
        $vk = [byte](Key-Vk $k[1]); $sc = [byte][OraclePW]::MapVirtualKey($vk, 0)
        if ($script:kphase -eq 0 -and $now -ge $k[0]) {
            $p.Refresh(); [void][OraclePW]::SetForegroundWindow($p.MainWindowHandle)
            if (($k[1] -ge 1 -and $k[1] -le 26) -or ($k[1] -ge 1001 -and $k[1] -le 1026)) { [OraclePW]::keybd_event(0x11, 0x1D, 0, [IntPtr]::Zero) }
            if ($k[1] -ge 1001 -and $k[1] -le 1026) { [OraclePW]::keybd_event(0x12, 0x38, 0, [IntPtr]::Zero) }
            [OraclePW]::keybd_event($vk, $sc, 0, [IntPtr]::Zero); $script:kphase = 1
        } elseif ($script:kphase -eq 1 -and $now -ge $k[0] + 0.1) {
            [OraclePW]::keybd_event($vk, $sc, 2, [IntPtr]::Zero); $script:kphase = 0; $script:ki++
            if ($k[1] -ge 1001 -and $k[1] -le 1026) { [OraclePW]::keybd_event(0x12, 0x38, 2, [IntPtr]::Zero) }
            if (($k[1] -ge 1 -and $k[1] -le 26) -or ($k[1] -ge 1001 -and $k[1] -le 1026)) { [OraclePW]::keybd_event(0x11, 0x1D, 2, [IntPtr]::Zero) }
            Write-Host ("key {0} at {1:N1} s" -f $k[1], $now)
        }
    }
    if ($script:ci -lt $script:clickList.Count) {
        $c = $script:clickList[$script:ci]
        if ($script:phase -eq 0 -and $now -ge $c[0]) {
            $script:pinX = $c[1]; $script:pinY = $c[2]; $script:phase = 1; $script:pinning = $true
        } elseif ($script:phase -eq 1 -and $now -ge $c[0] + 0.4) {
            Pin-Cursor $p; [OraclePW]::mouse_event(2, 0, 0, 0, [IntPtr]::Zero); $script:phase = 2
        } elseif ($script:phase -eq 2 -and $now -ge $c[0] + 0.5) {
            [OraclePW]::mouse_event(4, 0, 0, 0, [IntPtr]::Zero); $script:phase = 0; $script:ci++
            Write-Host ("click at ({0},{1}), {2:N1} s" -f $c[1], $c[2], $now)
        }
    }
    if ($script:pinning) { Pin-Cursor $p }
    if ($Offscreen) { Hide-Window $p }
}
function Step-Until($t) {
    while (((Get-Date) - $start).TotalSeconds -lt $t -and -not $p.HasExited) { Step-Once; Start-Sleep -Milliseconds 20 }
}
# The game's 320x200 in the client area with -Pixels: stretch mode "center" places it at
# ((W - 320) / 2, (H - 200) / 2), integer division (windowed.h, populateDisplayAreaDrawRect).
function Game-Rect($r) {
    if ($r.Rt -lt 320 -or $r.B -lt 200) { throw "client area $($r.Rt)x$($r.B) is smaller than 320x200" }
    New-Object System.Drawing.Rectangle([int][Math]::Floor(($r.Rt - 320) / 2), [int][Math]::Floor(($r.B - 200) / 2), 320, 200)
}
$list = @(); if ($Shots) { $list = $Shots.Split(",") | ForEach-Object { [double]$_ } }
foreach ($s in $list) {
    Step-Until $s
    $p.Refresh(); $h = $p.MainWindowHandle
    if ($h -eq [IntPtr]::Zero) { Write-Host "no window at $s s"; continue }
    $r = New-Object OraclePW+R; [void][OraclePW]::GetClientRect($h, [ref]$r)
    $bmp = New-Object System.Drawing.Bitmap($r.Rt, $r.B); $g = [System.Drawing.Graphics]::FromImage($bmp)
    $hdc = $g.GetHdc(); [void][OraclePW]::PrintWindow($h, $hdc, 3); $g.ReleaseHdc($hdc)
    $keep = $bmp; if ($Pixels) { $keep = $bmp.Clone((Game-Rect $r), $bmp.PixelFormat) }
    $keep.Save((Join-Path $dir ("{0}_{1}s.png" -f $Tag, $s)), [System.Drawing.Imaging.ImageFormat]::Png)
    if ($Pixels) { $keep.Dispose() }
    $g.Dispose(); $bmp.Dispose()
}
# -Burst "a,b": from a to b seconds, the window as fast as it can be captured, reduced to the
# game's 320x240 (nearest neighbour), named by milliseconds: positions frame by frame, where
# the trace has none.  With -Pixels each capture is the client area as it is (320x200, the
# game's own pixels), and a capture equal to the one before is not saved: what is left is the
# sequence of distinct screens ScummVM showed, for tools/shot_cmp.py.
if ($Burst) {
    $a, $b = $Burst.Split(",") | ForEach-Object { [double]$_ }
    Step-Until $a
    # the window may not exist yet, or have no client area (ScummVM still starting): wait for it
    $r = New-Object OraclePW+R
    do {
        Step-Once; Start-Sleep -Milliseconds 20
        $p.Refresh(); $h = $p.MainWindowHandle
        if ($h -ne [IntPtr]::Zero) { [void][OraclePW]::GetClientRect($h, [ref]$r) }
    } while ($h -eq [IntPtr]::Zero -or $r.Rt -lt 320 -or $r.B -lt 200)
    $bmp = New-Object System.Drawing.Bitmap($r.Rt, $r.B); $g = [System.Drawing.Graphics]::FromImage($bmp)
    $small = New-Object System.Drawing.Bitmap(320, 240); $gs = [System.Drawing.Graphics]::FromImage($small)
    $gs.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::NearestNeighbor
    $gs.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::Half
    $scale = [Math]::Min($r.Rt / 320.0, $r.B / 240.0)
    $src = New-Object System.Drawing.RectangleF((($r.Rt - 320 * $scale) / 2), (($r.B - 240 * $scale) / 2), (320 * $scale), (240 * $scale))
    $dst = New-Object System.Drawing.RectangleF(0, 0, 320, 240)
    New-Item -ItemType Directory -Force (Join-Path $dir "$Tag.burst") | Out-Null
    Remove-Item (Join-Path $dir "$Tag.burst\*.png") -ErrorAction SilentlyContinue
    if ($Pixels) { $grect = Game-Rect $r }
    $prev = $null
    while (((Get-Date) - $start).TotalSeconds -lt $b) {
        Step-Once
        # ScummVM may resize its window after the first frames (it keeps a 640x400 minimum and
        # centres the game in it): the capture and the game's rectangle follow the client area
        $r2 = New-Object OraclePW+R; [void][OraclePW]::GetClientRect($h, [ref]$r2)
        if ($r2.Rt -ne $r.Rt -or $r2.B -ne $r.B) {
            if ($r2.Rt -lt 320 -or $r2.B -lt 200) { continue }
            $r = $r2; $g.Dispose(); $bmp.Dispose()
            $bmp = New-Object System.Drawing.Bitmap($r.Rt, $r.B); $g = [System.Drawing.Graphics]::FromImage($bmp)
            $scale = [Math]::Min($r.Rt / 320.0, $r.B / 240.0)
            $src = New-Object System.Drawing.RectangleF((($r.Rt - 320 * $scale) / 2), (($r.B - 240 * $scale) / 2), (320 * $scale), (240 * $scale))
            if ($Pixels) { $grect = Game-Rect $r }
        }
        $ms = [int](((Get-Date) - $start).TotalMilliseconds)
        $hdc = $g.GetHdc(); [void][OraclePW]::PrintWindow($h, $hdc, 3); $g.ReleaseHdc($hdc)
        if ($Pixels) {
            $crop = $bmp.Clone($grect, $bmp.PixelFormat)
            $ms0 = New-Object System.IO.MemoryStream
            $crop.Save($ms0, [System.Drawing.Imaging.ImageFormat]::Bmp)
            $bytes = $ms0.ToArray(); $ms0.Dispose()
            if ($prev -ne $null -and [System.Linq.Enumerable]::SequenceEqual([byte[]]$prev, [byte[]]$bytes)) { $crop.Dispose(); continue }
            $prev = $bytes
            $crop.Save((Join-Path $dir ("$Tag.burst\{0:D6}.png" -f $ms)), [System.Drawing.Imaging.ImageFormat]::Png)
            $crop.Dispose()
        } else {
            $gs.DrawImage($bmp, $dst, $src, [System.Drawing.GraphicsUnit]::Pixel)
            $small.Save((Join-Path $dir ("$Tag.burst\{0:D6}.png" -f $ms)), [System.Drawing.Imaging.ImageFormat]::Png)
        }
    }
    $g.Dispose(); $bmp.Dispose(); $gs.Dispose(); $small.Dispose()
}
Step-Until $Secs
if (-not $p.HasExited) { [void]$p.CloseMainWindow() }
if (-not $p.WaitForExit(8000)) { Write-Host "ScummVM did not close: killed (trace may be cut)"; Stop-Process -Id $p.Id -Force }
$n = (Select-String -Path $out -Pattern '^Script ' | Measure-Object).Count
Write-Host "oracle: $out, $n opcode lines"
