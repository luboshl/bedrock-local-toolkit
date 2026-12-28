using System.ComponentModel;
using System.Diagnostics;
using System.IO;

namespace MinecraftClient.Launcher;

internal sealed class UnsupportedBuildException(string message) : InvalidOperationException(message);

internal static class ModuleStartup
{
    internal static void ConfirmStart(uint result, Func<bool> active)
    {
        // StartGameMod reports validation failures before a worker can write feature logs.
        if (result == 4)
            throw new UnsupportedBuildException("The native module rejected this Minecraft build during compatibility validation.");
        if (result == 0)
            throw new InvalidOperationException("The native module could not start the toolkit worker.");
        if (result != 1 || !active())
            throw new InvalidOperationException("The toolkit worker did not confirm startup. Check Client Menu DirectComposition and input initialization in the diagnostics.");
    }

    internal static void RequireAssets(string directory)
    {
        foreach (var name in new[] { "GameMod.dll", "menu-avatar.bmp", "menu-icons.png" })
            if (!File.Exists(Path.Combine(directory, name)))
                throw new FileNotFoundException($"{name} is missing. Re-extract the complete release ZIP.", name);
    }

    [System.Runtime.Versioning.SupportedOSPlatform("windows")]
    internal static bool Active(int processId, int waitMs = 0)
    {
        // Release the wait handle periodically so a failed worker can retire
        // its session marker and a corrected launch can start immediately.
        var start = Environment.TickCount64;
        do
        {
            if (!EventWaitHandle.TryOpenExisting($@"Local\BedrockLocalToolkit-Active-{processId}", out var signal))
                return false;
            using (signal)
            {
                var remaining = Math.Max(0, waitMs - (Environment.TickCount64 - start));
                if (signal.WaitOne((int)Math.Min(250, remaining))) return true;
            }
        }
        while (Environment.TickCount64 - start < waitMs);
        return false;
    }

    [System.Runtime.Versioning.SupportedOSPlatform("windows")]
    internal static bool HasSession(int processId)
    {
        if (!EventWaitHandle.TryOpenExisting($@"Local\BedrockLocalToolkit-Active-{processId}", out var signal))
            return false;
        signal.Dispose();
        return true; // An unsignaled session can be starting or closing.
    }

    internal readonly record struct Image(string Path, nint Address, int Size)
    {
        internal bool Matches(Image? current) => current is { } other &&
            Address == other.Address && Size == other.Size &&
            string.Equals(Path, other.Path, StringComparison.OrdinalIgnoreCase);
    }

    internal static Image WaitForImage(Func<Image?> inspect, TimeSpan timeout)
    {
        var clock = Stopwatch.StartNew();
        do
        {
            try
            {
                if (inspect() is { } image) return image;
            }
            catch (Exception ex) when (ex is Win32Exception or IOException)
            {
                // Retry a transient inspection within the original deadline.
                // An explicit identity mismatch is rejected by the caller.
            }
            Thread.Sleep(50);
        }
        while (clock.Elapsed < timeout);
        throw new TimeoutException("The newly loaded toolkit could not be verified in time.");
    }

    internal sealed class NotScheduled(int error)
        : Win32Exception(error, "Could not schedule toolkit initialization.") { }

    // This transaction applies only to a confirmed fresh load. Once startup
    // might have begun, its lifetime belongs exclusively to the worker.
    internal static uint StartFresh(Image loaded, string expectedPath, uint loadResult,
        Func<Image?> inspectUnused, Func<nint> resolve, Func<nint, uint> start,
        Func<nint, bool> release, Action<string> log)
    {
        if (loadResult == 0 || loaded.Address == 0 || loaded.Size <= 0 ||
            unchecked((uint)loaded.Address) != loadResult ||
            !string.Equals(loaded.Path, expectedPath, StringComparison.OrdinalIgnoreCase))
            throw new InvalidOperationException("The newly loaded toolkit could not be verified.");

        void ReleaseUnused()
        {
            try
            {
                if (!loaded.Matches(inspectUnused()) || !release(loaded.Address))
                    log("Could not confirm cleanup of the unused toolkit load.");
            }
            catch (Exception ex) when (ex is Win32Exception or InvalidOperationException or TimeoutException
                or IOException or UnauthorizedAccessException)
            {
                log("Could not confirm cleanup of the unused toolkit load.");
            }
        }

        nint entry;
        Image? current;
        try
        {
            entry = resolve();
            current = inspectUnused();
        }
        catch (Exception ex) when (ex is Win32Exception or IOException)
        {
            ReleaseUnused();
            throw;
        }
        if (entry < loaded.Address || entry - loaded.Address >= loaded.Size || !loaded.Matches(current))
            throw new InvalidOperationException("The toolkit session changed before startup.");
        try { return start(entry); }
        catch (NotScheduled)
        {
            ReleaseUnused();
            throw;
        }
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
            try
            {
                if (!loaded()) return true;
                if (active()) return false;
            }
            catch (Exception ex) when (ex is Win32Exception { NativeErrorCode: 299 or 24 } or IOException)
            {
                // A changing module list can return ERROR_PARTIAL_COPY or
                // ERROR_BAD_LENGTH during unload. Retry within this deadline.
                // A path mismatch, denied access or other error still fails.
            }
            cancellationToken.WaitHandle.WaitOne(50);
        }
    }
}
