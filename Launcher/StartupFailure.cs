namespace MinecraftClient.Launcher;

internal static class StartupFailure
{
    internal const string NoticeGate = @"Local\BedrockLocalToolkit-Notice";

    internal static bool TryClaim(Mutex gate)
    {
        try { return gate.WaitOne(0); }
        catch (AbandonedMutexException) { return true; }
    }

    internal static async Task ReportAsync(Exception failure, Func<string, bool> log,
        Func<Task> showNotice, Action<string> showDetails)
    {
        var logged = log($"Startup failed: {failure}");
        try
        {
            await showNotice();
            if (logged) return;
        }
        catch (Exception noticeError)
        {
            log($"Cannot display startup notice: {noticeError.Message}");
        }
        showDetails(failure.Message);
    }
}
