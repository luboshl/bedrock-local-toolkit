using System.Diagnostics;
using System.IO;

namespace MinecraftClient.Launcher;

internal static class ModuleStartup
{
    internal static void RequireAssets(string directory)
    {
        foreach (var name in new[] { "GameMod.dll", "menu-avatar.bmp" })
            if (!File.Exists(Path.Combine(directory, name)))
                throw new FileNotFoundException($"{name} is missing. Re-extract the complete release ZIP.", name);
    }

    [System.Runtime.Versioning.SupportedOSPlatform("windows")]
    internal static bool Active(int processId, int waitMs = 0)
    {
        if (!EventWaitHandle.TryOpenExisting($@"Local\BedrockLocalToolkit-Active-{processId}", out var signal))
            return false;
        using (signal) return signal.WaitOne(waitMs);
    }

    // Only the fresh-load path initializes a module. A same-path session
    // either reports active, finishes unloading, or times out safely.
    internal static bool NeedsStart(Func<bool> loaded, Func<bool> active,
        CancellationToken cancellationToken, TimeSpan timeout)
    {
        var clock = Stopwatch.StartNew();
        while (true)
        {
            cancellationToken.ThrowIfCancellationRequested();
            if (clock.Elapsed >= timeout)
                throw new TimeoutException("Timed out waiting for safe toolkit shutdown. Minecraft was left running.");
            if (!loaded()) return true;
            if (active()) return false;
            cancellationToken.WaitHandle.WaitOne(50);
        }
    }
}
