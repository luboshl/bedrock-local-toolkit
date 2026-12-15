namespace MinecraftClient.Launcher;

// Use physical client pixels for the same minimum and caps as the DXGI panel.
// Only the final window rectangle (including glow padding) is in WPF units.
internal readonly record struct NoticeLayout(double Left, double Top, double Width, double Height)
{
    internal static NoticeLayout At(double left, double top, double width, double height,
        double dipPerPixelX, double dipPerPixelY, double progress)
    {
        var h = Math.Min(Math.Max(36, height * .068), Math.Min(height * .14, width * .18));
        return new NoticeLayout(
            (left + width / 2 - 2.16 * h) * dipPerPixelX,
            (top + (-1.32 + 1.56 * progress) * h) * dipPerPixelY,
            4.32 * h * dipPerPixelX, 1.32 * h * dipPerPixelY);
    }
}
