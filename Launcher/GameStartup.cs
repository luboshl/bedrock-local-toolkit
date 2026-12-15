using System.Diagnostics;
using System.Runtime.InteropServices;

namespace MinecraftClient.Launcher;

internal static class GameStartup
{
    private const string GameAppId = GameModuleLauncher.PackageFamily + "!Game";
    private static readonly TimeSpan GameWait = TimeSpan.FromSeconds(90);
    internal static nint GameWindow { get; private set; }

    internal static Task RunAsync(CancellationToken cancellationToken = default) =>
        Task.Run(async () =>
        {
            var settings = ToolkitSettings.Load();
            void Trace(string message)
            {
                if (settings.DiagnosticsEnabled)
                    LauncherLog.Write(message);
            }

            Trace("Reading toolkit settings…");
            if (!settings.Validate())
                LauncherLog.Write("Invalid feature settings in bedrock-toolkit.ini. Startup will use the module's validated defaults where required.");

            Trace("Looking for Minecraft for Windows…");
            var reused = HasRunningGame();
            if (!reused)
            {
                cancellationToken.ThrowIfCancellationRequested();
                Trace("Starting Minecraft for Windows…");
                Trace($"Windows accepted Minecraft activation (initial PID {ActivateGame()}).");
            }

            Trace("Waiting for the Minecraft window (up to 90 seconds)…");
            var processId = await WaitForGameWindowAsync(cancellationToken).ConfigureAwait(false);
            using (var game = Process.GetProcessById(processId))
                GameWindow = game.MainWindowHandle;
            Trace(reused ? "Checking the existing Minecraft session…" : "Checking the new Minecraft session…");
            if (settings.AllowUnsupportedVersion)
                Trace("Experimental compatibility enabled. Feature validation remains mandatory.");

            Trace("Verifying the game and starting the toolkit module…");
            GameModuleLauncher.Start(processId, settings.AllowUnsupportedVersion, Trace, cancellationToken);
        }, cancellationToken);

    private static bool HasRunningGame() => FindGameProcesses(needsWindow: false).Length > 0;

    private static int[] FindGameProcesses(bool needsWindow)
    {
        using var launcher = Process.GetCurrentProcess();
        var processes = Process.GetProcessesByName(GameModuleLauncher.ProcessName);
        try
        {
            var sessionId = launcher.SessionId;
            var candidates = new List<int>();
            foreach (var process in processes)
            {
                try
                {
                    if (!process.HasExited && process.SessionId == sessionId &&
                        (!needsWindow || process.MainWindowHandle != IntPtr.Zero))
                        candidates.Add(process.Id);
                }
                catch (InvalidOperationException) when (process.HasExited)
                {
                    // The process exited while Windows was enumerating its session or window.
                }
            }
            return candidates.ToArray();
        }
        finally
        {
            foreach (var process in processes)
                process.Dispose();
        }
    }

    private static int ActivateGame()
    {
        const int errorInsufficientBuffer = 122;
        uint packages = 0;
        uint length = 0;
        var result = GetPackagesByPackageFamily(GameModuleLauncher.PackageFamily, ref packages, IntPtr.Zero,
            ref length, IntPtr.Zero);
        if (result == 0 && packages == 0)
            throw new InvalidOperationException("Minecraft for Windows is missing. Install or re-register it from Microsoft Store or the Xbox app, then open the toolkit again.");

        if (result is not (0 or errorInsufficientBuffer))
            throw new System.ComponentModel.Win32Exception(result, "Windows could not check the Minecraft for Windows installation. Try opening Minecraft from Start, then open the toolkit again.");

        var manager = (IApplicationActivationManager)new ApplicationActivationManager();
        try
        {
            manager.ActivateApplication(GameAppId, null, 2, out var processId); // AO_NOERRORUI
            return checked((int)processId);
        }
        catch (COMException ex)
        {
            throw new InvalidOperationException(
                $"Windows could not open Minecraft for Windows (0x{ex.HResult:X8}). Try opening it from Start or repair the installation, then open the toolkit again.", ex);
        }
        finally
        {
            Marshal.ReleaseComObject(manager);
        }
    }

    private static async Task<int> WaitForGameWindowAsync(CancellationToken cancellationToken)
    {
        var elapsed = Stopwatch.StartNew();
        do
        {
            cancellationToken.ThrowIfCancellationRequested();
            // Minecraft may replace its initial activation process before opening its window.
            var candidates = FindGameProcesses(needsWindow: true);
            if (candidates.Length > 1)
                throw new InvalidOperationException("More than one Minecraft for Windows window is open. Save and close extra sessions, then open the toolkit again.");
            if (candidates.Length == 1)
                return candidates[0];
            await Task.Delay(250, cancellationToken).ConfigureAwait(false);
        } while (elapsed.Elapsed < GameWait);

        throw new TimeoutException("Minecraft for Windows did not open a window within 90 seconds. Check for a game or sign-in prompt, then open the toolkit again.");
    }

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    private static extern int GetPackagesByPackageFamily(string packageFamilyName, ref uint count,
        IntPtr packageFullNames, ref uint bufferLength, IntPtr buffer);

    [ComImport, Guid("45BA127D-10A8-46EA-8AB7-56EA9078943C")]
    private class ApplicationActivationManager;

    [ComImport, Guid("2e941141-7f97-4756-ba1d-9decde894a3d"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IApplicationActivationManager
    {
        void ActivateApplication([MarshalAs(UnmanagedType.LPWStr)] string appUserModelId,
            [MarshalAs(UnmanagedType.LPWStr)] string? arguments, uint options, out uint processId);
    }
}
