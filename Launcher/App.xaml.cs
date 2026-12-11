using System.Windows;

namespace MinecraftClient.Launcher;

public partial class App : Application
{
    private SingleInstance? instance;

    protected override async void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);
        try
        {
            instance = new SingleInstance();
            if (instance.IsPrimary)
                await GameStartup.RunAsync();
            Shutdown();
        }
        catch (Exception ex)
        {
            var logged = LauncherLog.Write($"Startup failed: {ex}");
            var message = logged ? $"{ex.Message}\n\nLog: {LauncherLog.FilePath}" : ex.Message;
            MessageBox.Show(message, "Bedrock Local Toolkit", MessageBoxButton.OK, MessageBoxImage.Error);
            Shutdown(1);
        }
    }

    protected override void OnExit(ExitEventArgs e)
    {
        instance?.Dispose();
        base.OnExit(e);
    }
}
