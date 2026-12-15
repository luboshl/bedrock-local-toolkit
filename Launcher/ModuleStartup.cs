using System.Diagnostics;

namespace MinecraftClient.Launcher;

internal static class ModuleStartup
{
    // Keep the worker mapped from address lookup until the export returns.
    // Never hold this gate while polling for unload or between diagnostics.
    internal static T WithModule<T>(int processId, Func<T> call, TimeSpan timeout)
    {
        using var gate = new Mutex(false, $@"Local\BedrockLocalToolkit-Launch-{processId}");
        try
        {
            if (!gate.WaitOne(timeout))
                throw new TimeoutException("Timed out waiting for safe toolkit shutdown.");
        }
        catch (AbandonedMutexException)
        {
            // We own the mutex. The caller still verifies the current module.
        }
        try { return call(); }
        finally { gate.ReleaseMutex(); }
    }

    internal static void Run(int processId, Func<bool> tryStart, Func<bool> stillLoaded,
        CancellationToken cancellationToken, TimeSpan timeout)
    {
        var clock = Stopwatch.StartNew();
        TimeSpan Remaining()
        {
            cancellationToken.ThrowIfCancellationRequested();
            var remaining = timeout - clock.Elapsed;
            if (remaining <= TimeSpan.Zero)
                throw new TimeoutException("Timed out waiting for safe toolkit shutdown. Minecraft was left running.");
            return remaining;
        }

        for (var attempt = 0; attempt < 2; ++attempt)
        {
            if (WithModule(processId, () =>
            {
                Remaining();
                return tryStart();
            }, Remaining())) return;

            if (attempt != 0) break;
            while (stillLoaded())
            {
                Remaining();
                cancellationToken.WaitHandle.WaitOne(50);
            }
        }
        throw new InvalidOperationException("The toolkit was closing again during relaunch.");
    }
}
