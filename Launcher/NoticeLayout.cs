namespace MinecraftClient.Launcher;

// Use physical client pixels for the same minimum and caps as the DXGI panel.
// Keep the full transparent viewport through both slides. Shrinking a layered
// window can cut off the previous frame before WPF has drawn its replacement.
internal readonly record struct NoticeLayout(double Left, double Top, double Width, double Height, double ArtworkTop)
{
    // Same fixed viewport as the native atlas, including its glow.
    internal const double Span = 1024;
    internal const double Aspect = Span / 200;
    internal bool ShowsLabel { get; private init; }
    internal static double Arrival(double progress) => 1 - Math.Pow(Math.Max(0, 1 - 2 * progress), 3);
    internal static double Expansion(double progress)
    {
        var t = Math.Max(0, 2 * progress - 1);
        return t * t * (3 - 2 * t);
    }

    internal static NoticeLayout At(double left, double top, double width, double height,
        double dipPerPixelX, double dipPerPixelY, double progress)
    {
        var h = Math.Min(height * .135, width * .92 / Aspect);
        var y = (-1.32 + 1.4 * Arrival(progress)) * h;
        return new NoticeLayout(
            (left + width / 2 - Aspect * h / 2) * dipPerPixelX,
            (top + Math.Max(0, y)) * dipPerPixelY,
            Aspect * h * dipPerPixelX, 1.32 * h * dipPerPixelY, Math.Min(0, y) * dipPerPixelY)
            { ShowsLabel = Expansion(progress) >= .99 };
    }
}

internal sealed class NoticePresentation
{
    private bool scheduled;
    private bool shown;

    internal void Observe(NoticeLayout frame, Action<Action> afterRender)
    {
        if (scheduled || !frame.ShowsLabel) return;
        scheduled = true;
        afterRender(() => shown = true);
    }

    internal void RequireShown()
    {
        if (!shown)
            throw new TimeoutException("The startup notice did not reach a readable frame.");
    }
}
