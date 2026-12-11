using System.Diagnostics;
using System.Security.Principal;

namespace MinecraftClient.Launcher;

internal sealed class SingleInstance : IDisposable
{
    private readonly Mutex mutex;

    internal SingleInstance()
    {
        using var identity = WindowsIdentity.GetCurrent();
        using var process = Process.GetCurrentProcess();
        mutex = new Mutex(false, $@"Local\BedrockLocalToolkit-{identity.User?.Value}-{process.SessionId}");
        try
        {
            IsPrimary = mutex.WaitOne(0);
        }
        catch (AbandonedMutexException)
        {
            IsPrimary = true;
        }
    }

    internal bool IsPrimary { get; }

    public void Dispose()
    {
        if (IsPrimary)
            mutex.ReleaseMutex();
        mutex.Dispose();
    }
}
