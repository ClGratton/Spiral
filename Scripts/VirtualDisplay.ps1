<#
.SYNOPSIS
Runs a command while a Parsec virtual monitor exists, then removes the monitor.
.DESCRIPTION
The command gets VDISPLAY_X, VDISPLAY_Y, VDISPLAY_WIDTH, VDISPLAY_HEIGHT and VDISPLAY_DEVICE
(physical pixels, virtual-desktop coordinates). The script exits with the command's exit code,
124 on timeout. The command and its children are killed when the script ends, however it ends.
The driver removes the monitor by itself about a second after its pings stop, so a killed helper
leaves nothing behind. No administrator rights needed. -Status only lists the active monitors.
Protocol: https://github.com/nomi-san/parsec-vdd/blob/main/core/parsec-vdd.h
.EXAMPLE
& Scripts/VirtualDisplay.ps1 -FilePath pwsh -ArgumentList '-NoProfile', '-Command', '$env:VDISPLAY_X'
#>
[CmdletBinding(DefaultParameterSetName = 'Run')]
param(
    [Parameter(ParameterSetName = 'Run', Mandatory, Position = 0)][string]$FilePath,
    [Parameter(ParameterSetName = 'Run', ValueFromRemainingArguments)][string[]]$ArgumentList = @(),
    [Parameter(ParameterSetName = 'Run')][ValidateRange(1, 86400)][int]$TimeoutSeconds = 600,
    [Parameter(ParameterSetName = 'Status', Mandatory)][switch]$Status
)
$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Threading;

public static class VDisplay
{
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    public struct DEVMODE {
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string DeviceName;
        public short SpecVersion, DriverVersion, Size, DriverExtra;
        public int Fields, X, Y, Orientation, FixedOutput;
        public short Color, Duplex, YResolution, TTOption, Collate;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string FormName;
        public short LogPixels;
        public int BitsPerPel, Width, Height, DisplayFlags, Frequency;
        public int IcmMethod, IcmIntent, MediaType, DitherType, Reserved1, Reserved2, PanningWidth, PanningHeight;
    }
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct DISPLAY_DEVICE {
        public int cb;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string DeviceName;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string DeviceString;
        public int StateFlags;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string DeviceID;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string DeviceKey;
    }
    public class Monitor {
        public string Device; public bool Virtual, Primary; public DEVMODE Mode;
        public override string ToString() {
            return Device + " " + Mode.Width + "x" + Mode.Height + "@" + Mode.Frequency + " at " + Mode.X + "," + Mode.Y +
                " rotation=" + Mode.Orientation + (Primary ? " primary" : "") + (Virtual ? " virtual" : "");
        }
    }

    [DllImport("user32.dll")] static extern bool SetProcessDpiAwarenessContext(IntPtr value);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern bool EnumDisplayDevicesW(string device, int index, ref DISPLAY_DEVICE info, int flags);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern bool EnumDisplaySettingsW(string device, int mode, ref DEVMODE info);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int ChangeDisplaySettingsExW(string device, ref DEVMODE mode, IntPtr hwnd, int flags, IntPtr param);

    public static List<Monitor> Monitors() {
        SetProcessDpiAwarenessContext(new IntPtr(-4)); // otherwise bounds are DPI-scaled
        var list = new List<Monitor>();
        var d = new DISPLAY_DEVICE(); d.cb = Marshal.SizeOf(typeof(DISPLAY_DEVICE));
        for (int i = 0; EnumDisplayDevicesW(null, i, ref d, 0); i++) {
            if ((d.StateFlags & 1) == 0) continue; // not part of the desktop
            var m = new DEVMODE(); m.Size = (short)Marshal.SizeOf(typeof(DEVMODE));
            if (!EnumDisplaySettingsW(d.DeviceName, -1, ref m)) throw new Win32Exception("Cannot read " + d.DeviceName);
            list.Add(new Monitor { Device = d.DeviceName, Mode = m, Primary = (d.StateFlags & 4) != 0,
                Virtual = d.DeviceString.Contains("Parsec Virtual Display") });
        }
        return list;
    }

    // Dynamic change only: nothing is written to the registry.
    public static void Move(Monitor monitor, int x, int y) {
        DEVMODE m = monitor.Mode; m.X = x; m.Y = y; m.Fields = 0x20;
        int result = ChangeDisplaySettingsExW(monitor.Device, ref m, IntPtr.Zero, 0, IntPtr.Zero);
        if (result != 0) throw new InvalidOperationException("Moving the virtual monitor failed: " + result);
    }
    public static void Restore(Monitor monitor) {
        DEVMODE m = monitor.Mode; m.Fields = 0x20 | 0x80 | 0x80000 | 0x100000 | 0x400000;
        ChangeDisplaySettingsExW(monitor.Device, ref m, IntPtr.Zero, monitor.Primary ? 0x10 : 0, IntPtr.Zero);
    }

    // ---- driver ----
    [StructLayout(LayoutKind.Sequential)] struct INTERFACE_DATA { public int cbSize; public Guid Class; public int Flags; public IntPtr Reserved; }
    [DllImport("setupapi.dll", CharSet = CharSet.Unicode)] static extern IntPtr SetupDiGetClassDevsW(ref Guid guid, IntPtr enumerator, IntPtr parent, int flags);
    [DllImport("setupapi.dll")] static extern bool SetupDiEnumDeviceInterfaces(IntPtr set, IntPtr info, ref Guid guid, int index, ref INTERFACE_DATA data);
    [DllImport("setupapi.dll", CharSet = CharSet.Unicode)] static extern bool SetupDiGetDeviceInterfaceDetailW(IntPtr set, ref INTERFACE_DATA data, IntPtr detail, int size, out int required, IntPtr info);
    [DllImport("setupapi.dll")] static extern bool SetupDiDestroyDeviceInfoList(IntPtr set);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr CreateFileW(string path, uint access, int share, IntPtr security, int disposition, int flags, IntPtr template);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool DeviceIoControl(IntPtr device, uint code, byte[] input, int inputSize, out int output, int outputSize, out int returned, IntPtr overlapped);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);

    static IntPtr device;
    static Thread pinger;
    static volatile bool stop;
    static int index = -1;

    static bool Ioctl(uint code, byte[] data, out int result) {
        var input = new byte[32];
        if (data != null) data.CopyTo(input, 0);
        int returned;
        return DeviceIoControl(device, code, input, input.Length, out result, 4, out returned, IntPtr.Zero);
    }

    static IntPtr OpenAdapter() {
        var guid = new Guid("00b41627-04c4-429e-a26e-0265cf50c8fa");
        IntPtr set = SetupDiGetClassDevsW(ref guid, IntPtr.Zero, IntPtr.Zero, 0x12);
        var data = new INTERFACE_DATA(); data.cbSize = Marshal.SizeOf(typeof(INTERFACE_DATA));
        IntPtr detail = Marshal.AllocHGlobal(2048);
        try {
            for (int i = 0; SetupDiEnumDeviceInterfaces(set, IntPtr.Zero, ref guid, i, ref data); i++) {
                int required;
                Marshal.WriteInt32(detail, IntPtr.Size == 8 ? 8 : 6);
                if (!SetupDiGetDeviceInterfaceDetailW(set, ref data, detail, 2048, out required, IntPtr.Zero)) continue;
                IntPtr handle = CreateFileW(Marshal.PtrToStringUni(IntPtr.Add(detail, 4)), 0xC0000000, 3, IntPtr.Zero, 3, 0x80, IntPtr.Zero);
                if (handle != new IntPtr(-1)) return handle;
            }
        } finally { Marshal.FreeHGlobal(detail); SetupDiDestroyDeviceInfoList(set); }
        throw new InvalidOperationException("Parsec virtual display adapter not found or not openable.");
    }

    public static void Add() {
        device = OpenAdapter();
        if (!Ioctl(0x0022e004, null, out index)) { index = -1; throw new Win32Exception(Marshal.GetLastWin32Error(), "Adding the virtual monitor failed"); }
        stop = false;
        // The driver drops the monitor unless pinged more often than every 100 ms.
        pinger = new Thread(() => { int ignored; while (!stop) { Ioctl(0x0022a00c, null, out ignored); Thread.Sleep(40); } });
        pinger.IsBackground = true;
        pinger.Priority = ThreadPriority.AboveNormal;
        pinger.Start();
    }

    public static void Remove() {
        if (device == IntPtr.Zero) return;
        stop = true;
        if (pinger != null) pinger.Join();
        int ignored;
        if (index >= 0) {
            Ioctl(0x0022a008, new byte[] { (byte)(index >> 8), (byte)index }, out ignored);
            Ioctl(0x0022a00c, null, out ignored);
        }
        CloseHandle(device);
        device = IntPtr.Zero; index = -1;
    }

    // ---- command, in a job that dies with this process ----
    [StructLayout(LayoutKind.Sequential)] struct BASIC_LIMITS { public long PerProcessTime, PerJobTime; public int LimitFlags; public IntPtr MinSet, MaxSet; public int ActiveProcesses; public IntPtr Affinity; public int Priority, Scheduling; }
    [StructLayout(LayoutKind.Sequential)] struct EXTENDED_LIMITS { public BASIC_LIMITS Basic; public long R1, R2, R3, R4, R5, R6; public IntPtr ProcessMemory, JobMemory, PeakProcess, PeakJob; }
    [StructLayout(LayoutKind.Sequential)] struct STARTUPINFO { public int cb; public IntPtr Reserved, Desktop, Title; public int X, Y, XSize, YSize, XChars, YChars, Fill, Flags; public short Show, Reserved2; public IntPtr Reserved3, StdInput, StdOutput, StdError; }
    [StructLayout(LayoutKind.Sequential)] struct PROCESS_INFORMATION { public IntPtr Process, Thread; public int ProcessId, ThreadId; }
    [DllImport("kernel32.dll")] static extern IntPtr CreateJobObjectW(IntPtr security, IntPtr name);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool SetInformationJobObject(IntPtr job, int infoClass, ref EXTENDED_LIMITS info, int size);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool AssignProcessToJobObject(IntPtr job, IntPtr process);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern bool CreateProcessW(string app, System.Text.StringBuilder commandLine, IntPtr pa, IntPtr ta, bool inherit, int flags, IntPtr env, string directory, ref STARTUPINFO startup, out PROCESS_INFORMATION info);
    [DllImport("kernel32.dll")] static extern IntPtr GetStdHandle(int which);
    [DllImport("kernel32.dll")] static extern int ResumeThread(IntPtr thread);
    [DllImport("kernel32.dll")] static extern int WaitForSingleObject(IntPtr handle, int milliseconds);
    [DllImport("kernel32.dll")] static extern bool GetExitCodeProcess(IntPtr process, out int code);
    [DllImport("kernel32.dll")] static extern bool TerminateProcess(IntPtr process, int code);

    static IntPtr job, process;

    public static void Start(string commandLine, string directory) {
        job = CreateJobObjectW(IntPtr.Zero, IntPtr.Zero);
        var limits = new EXTENDED_LIMITS(); limits.Basic.LimitFlags = 0x2000; // KILL_ON_JOB_CLOSE
        if (!SetInformationJobObject(job, 9, ref limits, Marshal.SizeOf(typeof(EXTENDED_LIMITS))))
            throw new Win32Exception(Marshal.GetLastWin32Error(), "Cannot configure the job object");
        var startup = new STARTUPINFO(); startup.cb = Marshal.SizeOf(typeof(STARTUPINFO));
        startup.Flags = 0x100; // pass our standard handles through
        startup.StdInput = GetStdHandle(-10); startup.StdOutput = GetStdHandle(-11); startup.StdError = GetStdHandle(-12);
        PROCESS_INFORMATION info;
        // Suspended until it is in the job, so it cannot spawn a child outside it.
        if (!CreateProcessW(null, new System.Text.StringBuilder(commandLine), IntPtr.Zero, IntPtr.Zero, true, 4, IntPtr.Zero, directory, ref startup, out info))
            throw new Win32Exception(Marshal.GetLastWin32Error(), "Cannot start: " + commandLine);
        process = info.Process;
        if (!AssignProcessToJobObject(job, process)) {
            int error = Marshal.GetLastWin32Error();
            TerminateProcess(process, 1);
            throw new Win32Exception(error, "Cannot put the command in the job object");
        }
        ResumeThread(info.Thread);
        CloseHandle(info.Thread);
    }

    // Null while the command is still running.
    public static int? Wait(int milliseconds) {
        if (WaitForSingleObject(process, milliseconds) != 0) return null;
        int code; GetExitCodeProcess(process, out code); return code;
    }

    public static void Kill() {
        if (job != IntPtr.Zero) CloseHandle(job);
        if (process != IntPtr.Zero) { WaitForSingleObject(process, 5000); CloseHandle(process); }
        job = process = IntPtr.Zero;
    }
}
'@

if ($Status) { [VDisplay]::Monitors() | ForEach-Object ToString; return }

# Standard Windows argv quoting.
function ConvertTo-Argument([string]$Value) {
    if ($Value -and $Value -notmatch '[\s"]') { return $Value }
    '"' + (($Value -replace '(\\*)"', '$1$1\"') -replace '(\\+)$', '$1$1') + '"'
}

function Get-RealState { ([VDisplay]::Monitors() | Where-Object { -not $_.Virtual } | ForEach-Object ToString) -join '; ' }

function Assert-RealUnchanged {
    if ((Get-RealState) -eq $expected) { return }
    $real | ForEach-Object { [VDisplay]::Restore($_) }
    throw "A real monitor changed; restore attempted. Expected: $expected. Now: $(Get-RealState)"
}

function Wait-Virtual([bool]$Present) {
    foreach ($attempt in 1..100) {
        $found = [VDisplay]::Monitors() | Where-Object Virtual
        if ([bool]$found -eq $Present) { return $found }
        Start-Sleep -Milliseconds 100
    }
    throw "Virtual monitor did not $(if ($Present) { 'appear' } else { 'disappear' }) within 10 s."
}

if ([VDisplay]::Monitors() | Where-Object Virtual) {
    throw 'A Parsec virtual monitor is already active (in use). Nothing was changed.'
}
$real = @([VDisplay]::Monitors())
$expected = Get-RealState
$names = 'VDISPLAY_X', 'VDISPLAY_Y', 'VDISPLAY_WIDTH', 'VDISPLAY_HEIGHT', 'VDISPLAY_DEVICE'
$saved = $names | ForEach-Object { [Environment]::GetEnvironmentVariable($_) }
$code = $null
try {
    [VDisplay]::Add()
    $virtual = Wait-Virtual $true
    # Touch the desktop only at one corner (bottom-right of the rightmost monitor): Windows requires
    # monitors to touch, so this leaves the cursor a single diagonal pixel to get across.
    $anchor = $real | Sort-Object { $_.Mode.X + $_.Mode.Width }, { $_.Mode.Y + $_.Mode.Height } | Select-Object -Last 1
    $x = $anchor.Mode.X + $anchor.Mode.Width
    $y = $anchor.Mode.Y + $anchor.Mode.Height
    [VDisplay]::Move($virtual, $x, $y)
    Start-Sleep -Milliseconds 1000 # let the topology settle before trusting it
    Assert-RealUnchanged
    $virtual = Wait-Virtual $true
    if ($virtual.Mode.X -ne $x -or $virtual.Mode.Y -ne $y) {
        Write-Warning "Windows placed the virtual monitor at $($virtual.Mode.X),$($virtual.Mode.Y), not $x,$y; the cursor may reach it."
    }
    $values = $virtual.Mode.X, $virtual.Mode.Y, $virtual.Mode.Width, $virtual.Mode.Height, $virtual.Device
    for ($i = 0; $i -lt $names.Count; $i++) { [Environment]::SetEnvironmentVariable($names[$i], [string]$values[$i]) }

    $line = (@($FilePath) + $ArgumentList | ForEach-Object { ConvertTo-Argument $_ }) -join ' '
    [VDisplay]::Start($line, (Get-Location).ProviderPath)
    $clock = [Diagnostics.Stopwatch]::StartNew()
    # Short waits keep Ctrl+C working.
    while ($null -eq ($code = [VDisplay]::Wait(200))) {
        if ($clock.Elapsed.TotalSeconds -ge $TimeoutSeconds) {
            Write-Warning "Command timed out after $TimeoutSeconds s."
            $code = 124
            break
        }
    }
}
finally {
    [VDisplay]::Kill() # before the monitor goes, so its windows never jump to a real one
    # What changed on the real monitors meanwhile, such as a game's resolution, is the person's choice.
    $real = @([VDisplay]::Monitors() | Where-Object { -not $_.Virtual })
    $expected = Get-RealState
    [VDisplay]::Remove()
    for ($i = 0; $i -lt $names.Count; $i++) { [Environment]::SetEnvironmentVariable($names[$i], $saved[$i]) }
    $null = Wait-Virtual $false
    Start-Sleep -Milliseconds 1000
    Assert-RealUnchanged
}
exit $code
