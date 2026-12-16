namespace MinecraftClient.Launcher;

// Use physical client pixels for the same minimum and caps as the DXGI panel.
// Keep the full transparent viewport through both slides. Shrinking a layered
// window can cut off the previous frame before WPF has drawn its replacement.
internal readonly record struct NoticeLayout(double Left, double Top, double Width, double Height, double ArtworkTop)
{
    // The centered label occupies 46% of the panel height. Its top edge
    // must clear the client boundary before the whole word can be read.
    internal bool ShowsLabel => ArtworkTop + Height * (.66 - .23) / 1.32 >= 0;

    internal static NoticeLayout At(double left, double top, double width, double height,
        double dipPerPixelX, double dipPerPixelY, double progress)
    {
        var h = Math.Min(Math.Max(36, height * .068), Math.Min(height * .14, width * .18));
        var y = (-1.32 + 1.56 * progress) * h;
        return new NoticeLayout(
            (left + width / 2 - 2.16 * h) * dipPerPixelX,
            (top + Math.Max(0, y)) * dipPerPixelY,
            4.32 * h * dipPerPixelX, 1.32 * h * dipPerPixelY, Math.Min(0, y) * dipPerPixelY);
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
