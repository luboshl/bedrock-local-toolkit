using System.IO;

namespace MinecraftClient.Launcher;

internal static class LauncherLog
{
    internal static string DirectoryPath { get; } = Path.Combine(AppContext.BaseDirectory, "logs");
    internal static string FilePath { get; } = Path.Combine(DirectoryPath, "latest.log");

    internal static bool Write(string message)
    {
        try
        {
            Directory.CreateDirectory(DirectoryPath);
            File.AppendAllText(FilePath, $"[{DateTimeOffset.Now:yyyy-MM-dd HH:mm:ss zzz}] {message}{Environment.NewLine}");
            return true;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            return false;
        }
    }
}
