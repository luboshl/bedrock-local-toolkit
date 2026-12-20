namespace MinecraftClient.Launcher;

internal readonly record struct GameProcess(int Id, nint Window);

internal static class GameWindowWait
{
    private static readonly TimeSpan Timeout = TimeSpan.FromSeconds(90);
    private static readonly TimeSpan PollInterval = TimeSpan.FromMilliseconds(250);

    internal static async Task<GameProcess> WaitAsync(Func<IReadOnlyList<GameProcess>> snapshot,
        Func<int> activate, Action<string> trace, CancellationToken cancellationToken,
        Func<TimeSpan> elapsed, Func<TimeSpan, CancellationToken, Task> delay)
    {
        var activated = false;
        var waitingForExisting = false;
        while (elapsed() < Timeout)
        {
            cancellationToken.ThrowIfCancellationRequested();
            var processes = snapshot();
            GameProcess? selected = null;
            foreach (var process in processes)
            {
                if (process.Window == 0) continue;
                if (selected is not null)
                    throw new InvalidOperationException("More than one Minecraft for Windows window is open. Save and close extra sessions, then open the toolkit again.");
                selected = process;
            }
            if (selected is { } game)
            {
                trace(activated ? "Checking the new Minecraft session…" : "Checking the existing Minecraft session…");
                return game;
            }

            // A windowless process may be starting or shutting down. Activate only
            // after it exits. Windows can replace the activation PID before showing
            // the game, so subsequent gaps must never trigger another activation.
            if (!activated && processes.Count == 0)
            {
                trace("Starting Minecraft for Windows…");
                cancellationToken.ThrowIfCancellationRequested();
                if (elapsed() >= Timeout) break;
                var initialId = activate();
                activated = true;
                trace($"Windows accepted Minecraft activation (initial PID {initialId}).");
            }
            else if (!activated && !waitingForExisting)
            {
                trace($"Waiting for Minecraft (PID {processes[0].Id}) to open a window or exit…");
                waitingForExisting = true;
            }

            var remaining = Timeout - elapsed();
            if (remaining <= TimeSpan.Zero) break;
            await delay(remaining < PollInterval ? remaining : PollInterval, cancellationToken).ConfigureAwait(false);
        }

        throw new TimeoutException("Minecraft for Windows did not open a window within 90 seconds. Check for a game or sign-in prompt, then open the toolkit again.");
    }
}
