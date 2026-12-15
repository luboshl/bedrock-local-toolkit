namespace MinecraftClient.Launcher;

// Use physical client pixels for the same minimum and caps as the DXGI panel.
// Clip the outer window, including glow padding, without scaling the artwork.
internal readonly record struct NoticeLayout(double Left, double Top, double Width, double Height,
    double ArtworkTop, double ArtworkHeight)
{
    internal static NoticeLayout At(double left, double top, double width, double height,
        double dipPerPixelX, double dipPerPixelY, double progress)
    {
        var h = Math.Min(Math.Max(36, height * .068), Math.Min(height * .14, width * .18));
        var y = (-1.32 + 1.56 * progress) * h;
        var artworkHeight = 1.32 * h;
        var clipped = Math.Max(0, -y);
        return new NoticeLayout(
            (left + width / 2 - 2.16 * h) * dipPerPixelX,
            (top + Math.Max(0, y)) * dipPerPixelY,
            4.32 * h * dipPerPixelX, Math.Max(1, artworkHeight - clipped) * dipPerPixelY,
            -clipped * dipPerPixelY, artworkHeight * dipPerPixelY);
    }
}
