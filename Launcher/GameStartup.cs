using System.Diagnostics;
using System.Runtime.InteropServices;

namespace MinecraftClient.Launcher;

internal static class GameStartup
{
    private const string GameAppId = GameModuleLauncher.PackageFamily + "!Game";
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

            Trace("Waiting for the Minecraft window (up to 90 seconds)…");
            var timer = Stopwatch.StartNew();
            var game = await GameWindowWait.WaitAsync(FindGameProcesses, ActivateGame, Trace,
                cancellationToken, () => timer.Elapsed, Task.Delay).ConfigureAwait(false);
            GameWindow = game.Window;
            if (settings.AllowUnsupportedVersion)
                Trace("Experimental compatibility enabled. Feature validation remains mandatory.");

            Trace("Verifying the game and starting the toolkit module…");
            GameModuleLauncher.Start(game.Id, settings.AllowUnsupportedVersion, Trace, cancellationToken);
        }, cancellationToken);

    private static IReadOnlyList<GameProcess> FindGameProcesses()
    {
        using var launcher = Process.GetCurrentProcess();
        var processes = Process.GetProcessesByName(GameModuleLauncher.ProcessName);
        try
        {
            var sessionId = launcher.SessionId;
            var candidates = new List<GameProcess>();
            foreach (var process in processes)
            {
                try
                {
                    // Windows can publish the exit code several seconds before
                    // the process handle is signaled. Activation during teardown
                    // can succeed without actually creating a replacement game.
                    if (process.SessionId != sessionId || process.WaitForExit(0)) continue;
                    var window = process.HasExited ? IntPtr.Zero : process.MainWindowHandle;
                    candidates.Add(new GameProcess(process.Id, window));
                }
                catch (InvalidOperationException) when (process.WaitForExit(0))
                {
                    // The process exited while Windows was enumerating its session or window.
                }
            }
            return candidates;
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
        var result = GamePackages.GetPackagesByPackageFamily(GameModuleLauncher.PackageFamily, ref packages, null,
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

    [ComImport, Guid("45BA127D-10A8-46EA-8AB7-56EA9078943C")]
    private class ApplicationActivationManager;

    [ComImport, Guid("2e941141-7f97-4756-ba1d-9decde894a3d"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IApplicationActivationManager
    {
        void ActivateApplication([MarshalAs(UnmanagedType.LPWStr)] string appUserModelId,
            [MarshalAs(UnmanagedType.LPWStr)] string? arguments, uint options, out uint processId);
    }
}
