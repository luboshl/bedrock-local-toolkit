using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Effects;
using System.Windows.Shapes;

namespace MinecraftClient.Launcher;

// Keep the panel, shadow and text on one transparent surface. A system
// backdrop on the layered HWND also paints its padding during the fade.
internal sealed class NoticeArtwork : Canvas
{
    // Cache the scaled artwork so the glow and lettering do not have to
    // be rasterized again for every opacity or translation change.
    private readonly Viewbox artwork = new() { CacheMode = new BitmapCache() };
    private readonly TranslateTransform slide = new();

    internal NoticeArtwork(Typeface font, double pixelsPerDip)
    {
        ClipToBounds = true;
        artwork.RenderTransform = slide;
        Children.Add(artwork);

        const double h = 200, padding = .16 * h;
        // Include the displaced silhouette in the layout bounds. Only
        // the outer viewport clips the artwork as it crosses the client edge.
        var panel = new Grid { Width = 4 * h + 2 * padding, Height = h + 2 * padding };
        var shape = new RectangleGeometry(new Rect(padding, padding, 4 * h, h), .2 * h, .2 * h);
        var shadow = new RectangleGeometry(new Rect(padding, padding + .106 * h, 4 * h, h), .2 * h, .2 * h);
        panel.Children.Add(new Path
        {
            Data = new CombinedGeometry(GeometryCombineMode.Exclude, shadow, shape),
            Fill = new SolidColorBrush(Color.FromArgb(173, 0, 0, 0))
        });
        panel.Children.Add(new Path
        {
            Data = shape, Fill = new SolidColorBrush(Color.FromArgb(32, 255, 255, 255)),
            Effect = new DropShadowEffect { BlurRadius = h * .14, Opacity = .85, ShadowDepth = 0 }
        });
        var text = new FormattedText("ERROR", System.Globalization.CultureInfo.InvariantCulture,
            FlowDirection.LeftToRight, font, 120, Brushes.White, pixelsPerDip);
        panel.Children.Add(new Path
        {
            Data = text.BuildGeometry(new Point()), Fill = Brushes.White, Stretch = Stretch.Uniform,
            Height = h * .46, HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
            Effect = new DropShadowEffect { BlurRadius = h * .08, Opacity = .65, ShadowDepth = 0 }
        });
        artwork.Child = panel;
    }

    internal void Position(NoticeLayout layout, double progress)
    {
        artwork.Width = layout.Width;
        artwork.Height = layout.Height;
        slide.Y = layout.ArtworkTop;
        artwork.Opacity = progress;
    }
}
