// Runs a command on a desktop of its own, which nobody sees and which cannot take focus, reads
// the message window it opens there and closes it. Every process of the run is in a job that
// kills them when this call ends, however it ends.
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

public sealed class HiddenDesktopResult
{
    public string Title = "";
    public string Text = "";
    public int ExitCode = -1;
    public bool TimedOut;
    public int WindowsOnOwnDesktop; // windows of the run on the caller's desktop: must be 0
}

public static class HiddenDesktopRun
{
    delegate bool WindowProc(IntPtr window, IntPtr parameter);

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct StartupInfo
    {
        public int cb; public string lpReserved; public string lpDesktop; public string lpTitle;
        public int dwX, dwY, dwXSize, dwYSize, dwXCountChars, dwYCountChars, dwFillAttribute, dwFlags;
        public short wShowWindow, cbReserved2; public IntPtr lpReserved2, hStdInput, hStdOutput, hStdError;
    }
    [StructLayout(LayoutKind.Sequential)]
    struct ProcessInformation { public IntPtr hProcess, hThread; public int dwProcessId, dwThreadId; }
    [StructLayout(LayoutKind.Sequential)]
    struct JobLimits
    {
        public long PerProcessUserTimeLimit, PerJobUserTimeLimit; public uint LimitFlags;
        public UIntPtr MinimumWorkingSetSize, MaximumWorkingSetSize; public uint ActiveProcessLimit;
        public UIntPtr Affinity; public uint PriorityClass, SchedulingClass;
        public ulong ReadOps, WriteOps, OtherOps, ReadBytes, WriteBytes, OtherBytes;
        public UIntPtr ProcessMemoryLimit, JobMemoryLimit, PeakProcessMemoryUsed, PeakJobMemoryUsed;
    }

    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr CreateDesktop(string name, IntPtr device, IntPtr mode, int flags, uint access, IntPtr security);
    [DllImport("user32.dll")] static extern bool CloseDesktop(IntPtr desktop);
    [DllImport("user32.dll", SetLastError = true)] static extern bool SetThreadDesktop(IntPtr desktop);
    [DllImport("user32.dll")] static extern bool EnumWindows(WindowProc proc, IntPtr parameter);
    [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr window, WindowProc proc, IntPtr parameter);
    [DllImport("user32.dll")] static extern int GetWindowThreadProcessId(IntPtr window, out int process);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr window, StringBuilder name, int count);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr SendMessageTimeout(IntPtr window, uint message, IntPtr count, StringBuilder text, uint flags, uint timeout, out IntPtr result);
    [DllImport("user32.dll")] static extern bool PostMessage(IntPtr window, uint message, IntPtr w, IntPtr l);
    [DllImport("kernel32.dll")] static extern IntPtr CreateJobObject(IntPtr security, string name);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool SetInformationJobObject(IntPtr job, int kind, ref JobLimits limits, int size);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool AssignProcessToJobObject(IntPtr job, IntPtr process);
    [DllImport("kernel32.dll")] static extern bool IsProcessInJob(IntPtr process, IntPtr job, out bool result);
    [DllImport("kernel32.dll")] static extern IntPtr OpenProcess(uint access, bool inherit, int process);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool CreateProcess(string application, StringBuilder command, IntPtr processSecurity, IntPtr threadSecurity,
        bool inherit, uint flags, IntPtr environment, string directory, ref StartupInfo startup, out ProcessInformation process);
    [DllImport("kernel32.dll")] static extern uint ResumeThread(IntPtr thread);
    [DllImport("kernel32.dll")] static extern bool TerminateProcess(IntPtr process, uint code);
    [DllImport("kernel32.dll")] static extern uint WaitForSingleObject(IntPtr handle, uint milliseconds);
    [DllImport("kernel32.dll")] static extern bool GetExitCodeProcess(IntPtr process, out int code);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);

    static bool InJob(IntPtr window, IntPtr job)
    {
        int id; GetWindowThreadProcessId(window, out id);
        IntPtr process = OpenProcess(0x1000, false, id);
        bool result = false;
        if (process != IntPtr.Zero) { IsProcessInJob(process, job, out result); CloseHandle(process); }
        return result;
    }

    static string ClassOf(IntPtr window)
    {
        var name = new StringBuilder(256); GetClassName(window, name, name.Capacity); return name.ToString();
    }

    static string TextOf(IntPtr window)
    {
        var text = new StringBuilder(8192); IntPtr result;
        SendMessageTimeout(window, 0x000D /* WM_GETTEXT */, (IntPtr)text.Capacity, text, 2, 5000, out result);
        return text.ToString();
    }

    public static HiddenDesktopResult Run(string command, int timeoutMilliseconds)
    {
        var result = new HiddenDesktopResult();
        string name = "SpiralStartTest" + Guid.NewGuid().ToString("N");
        IntPtr desktop = CreateDesktop(name, IntPtr.Zero, IntPtr.Zero, 0, 0x10000000, IntPtr.Zero);
        if (desktop == IntPtr.Zero) throw new InvalidOperationException("no desktop: " + Marshal.GetLastWin32Error());
        IntPtr job = CreateJobObject(IntPtr.Zero, null);
        var process = new ProcessInformation();
        try
        {
            var limits = new JobLimits { LimitFlags = 0x2000 /* KILL_ON_JOB_CLOSE */ };
            if (!SetInformationJobObject(job, 9, ref limits, Marshal.SizeOf(typeof(JobLimits))))
                throw new InvalidOperationException("no job limit: " + Marshal.GetLastWin32Error());
            var startup = new StartupInfo { lpDesktop = @"winsta0\" + name };
            startup.cb = Marshal.SizeOf(typeof(StartupInfo));
            // Suspended, so that nothing of the run exists outside the job.
            if (!CreateProcess(null, new StringBuilder(command), IntPtr.Zero, IntPtr.Zero, false, 0x08000004, IntPtr.Zero, null, ref startup, out process))
                throw new InvalidOperationException("no process: " + Marshal.GetLastWin32Error());
            if (!AssignProcessToJobObject(job, process.hProcess))
            {
                TerminateProcess(process.hProcess, 1);
                throw new InvalidOperationException("no job: " + Marshal.GetLastWin32Error());
            }

            Exception failure = null;
            var caller = new List<IntPtr>();
            // A thread that has no window yet can move to the other desktop and talk to its windows.
            var reader = new Thread(() =>
            {
                try
                {
                    if (!SetThreadDesktop(desktop)) throw new InvalidOperationException("no thread desktop: " + Marshal.GetLastWin32Error());
                    var clock = System.Diagnostics.Stopwatch.StartNew();
                    while (clock.ElapsedMilliseconds < timeoutMilliseconds && WaitForSingleObject(process.hProcess, 100) != 0)
                    {
                        IntPtr box = IntPtr.Zero;
                        // On this thread, EnumWindows lists the windows of its desktop.
                        EnumWindows((window, p) => { if (ClassOf(window) == "#32770" && InJob(window, job)) box = window; return true; }, IntPtr.Zero);
                        if (box == IntPtr.Zero) continue;
                        var body = new StringBuilder();
                        EnumChildWindows(box, (child, p) => { if (ClassOf(child) == "Static") body.Append(TextOf(child)); return true; }, IntPtr.Zero);
                        if (body.Length == 0) continue;
                        result.Title = TextOf(box);
                        result.Text = body.ToString();
                        lock (caller) caller.Add(box);
                        PostMessage(box, 0x0010 /* WM_CLOSE */, IntPtr.Zero, IntPtr.Zero);
                        break;
                    }
                }
                catch (Exception e) { failure = e; }
            });
            ResumeThread(process.hThread);
            reader.Start();
            while (!reader.Join(100))
                EnumWindows((window, p) => { if (InJob(window, job)) result.WindowsOnOwnDesktop++; return true; }, IntPtr.Zero);
            if (failure != null) throw failure;
            result.TimedOut = WaitForSingleObject(process.hProcess, 30000) != 0;
            if (!result.TimedOut) GetExitCodeProcess(process.hProcess, out result.ExitCode);
            return result;
        }
        finally
        {
            CloseHandle(job);
            if (process.hThread != IntPtr.Zero) CloseHandle(process.hThread);
            if (process.hProcess != IntPtr.Zero) CloseHandle(process.hProcess);
            CloseDesktop(desktop);
        }
    }
}
