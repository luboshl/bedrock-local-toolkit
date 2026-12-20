using System.IO;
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
    private readonly Viewbox artwork = new();
    private readonly TranslateTransform slide = new();
    private readonly Rectangle panel = new()
    {
        Height = 200, RadiusX = 100, RadiusY = 100,
        Fill = new SolidColorBrush(Color.FromArgb(32, 255, 255, 255)),
        Effect = new DropShadowEffect { BlurRadius = 60, Opacity = .8, ShadowDepth = 0 }
    };
    private readonly Rectangle inset = new()
    {
        Height = 160, RadiusX = 80, RadiusY = 80, Fill = new SolidColorBrush(Color.FromArgb(184, 0, 0, 0))
    };
    private readonly Ellipse avatar = new() { Height = 160, Width = 160 };
    private readonly Canvas text = new() { Height = 160, CacheMode = new BitmapCache() };
    private readonly RectangleGeometry reveal = new();
    internal double Aspect { get; }

    internal static Typeface TitleFont(Typeface preferred, IEnumerable<string> registeredFiles)
    {
        if (preferred.TryGetGlyphTypeface(out _)) return preferred;
        foreach (var file in registeredFiles)
        {
            try
            {
                if (!File.Exists(file)) continue;
                var family = new FontFamily(new Uri(file).AbsoluteUri + "#Mojangles");
                var font = new Typeface(family, FontStyles.Normal, FontWeights.Normal, FontStretches.Normal);
                if (font.TryGetGlyphTypeface(out var glyph) &&
                    string.Equals(glyph.FontUri.LocalPath, file, StringComparison.OrdinalIgnoreCase)) return font;
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or FileFormatException)
            {
                // Incomplete installations may be the reason we are showing ERROR.
            }
        }
        return new Typeface(new FontFamily("Segoe UI"), FontStyles.Normal, FontWeights.Bold, FontStretches.Normal);
    }

    internal static Color Accent(string? raw) =>
        raw is { Length: 7 } && raw[0] == '#' && raw.AsSpan(1).IndexOfAnyExcept("0123456789abcdefABCDEF") < 0
            ? (Color)ColorConverter.ConvertFromString(raw) : Color.FromRgb(0, 186, 255);

    internal NoticeArtwork(Typeface font, double pixelsPerDip, Color accent, bool oldVersion)
    {
        ClipToBounds = true;
        artwork.RenderTransform = slide;
        Children.Add(artwork);
        var canvas = new Canvas { Height = 264 };
        artwork.Child = canvas;
        foreach (var element in new FrameworkElement[] { panel, inset, avatar, text })
        {
            canvas.Children.Add(element);
            SetTop(element, element == panel ? 32 : 52);
        }
        // The failure path must still work when the loose asset is missing.
        using var stream = typeof(NoticeArtwork).Assembly.GetManifestResourceStream("NoticeAvatar.bmp")!;
        var image = System.Windows.Media.Imaging.BitmapFrame.Create(stream,
            System.Windows.Media.Imaging.BitmapCreateOptions.None, System.Windows.Media.Imaging.BitmapCacheOption.OnLoad);
        avatar.Fill = new ImageBrush(image);
        text.Clip = reveal;
        Geometry Shape(string label) => new FormattedText(label, System.Globalization.CultureInfo.InvariantCulture,
            FlowDirection.LeftToRight, font, 120, Brushes.White, pixelsPerDip).BuildGeometry(new Point());
        var brand = Shape("SkyDon");
        var client = Shape("Client");
        var old = Shape("OLD Version");
        var error = Shape("ERROR");
        var status = oldVersion ? old : error;
        var scale = 56 / Math.Max(brand.Bounds.Height, client.Bounds.Height);
        var brandWidth = brand.Bounds.Width + 42 + client.Bounds.Width;
        var widest = Math.Max(Math.Max(brandWidth, Shape("Closing...").Bounds.Width),
            Math.Max(old.Bounds.Width, error.Bounds.Width));
        text.Width = Math.Max(300, Math.Ceiling(scale * Math.Max(brandWidth, status.Bounds.Width)));
        canvas.Width = 312 + Math.Max(300, Math.Ceiling(scale * widest));
        Aspect = canvas.Width / 200;
        inset.Clip = new RectangleGeometry(new Rect(80, 0, canvas.Width, 160));
        void Add(Geometry glyph, Brush fill, double left, double center)
        {
            var bounds = glyph.Bounds;
            glyph.Transform = new MatrixTransform(scale, 0, 0, scale, left - bounds.X * scale,
                center - (bounds.Y + bounds.Height / 2) * scale);
            text.Children.Add(new System.Windows.Shapes.Path { Data = glyph, Fill = fill });
        }
        var clientLeft = (brand.Bounds.Width + 42) * scale;
        Add(brand, new SolidColorBrush(accent), 0, 43);
        Add(client, Brushes.White, clientLeft, 43);
        Add(status, Brushes.Red, 0, 117);
    }

    internal void Position(NoticeLayout layout, double progress)
    {
        artwork.Width = layout.Width;
        artwork.Height = layout.Height;
        slide.Y = layout.ArtworkTop;
        artwork.Opacity = NoticeLayout.Arrival(progress);
        var expansion = NoticeLayout.Expansion(progress);
        var extra = (text.Width + 48) * expansion;
        panel.Width = 200 + extra;
        inset.Width = 160 + extra;
        var left = (200 * Aspect - panel.Width) / 2;
        SetLeft(panel, left);
        SetLeft(inset, left + 20);
        SetLeft(avatar, left + 20);
        SetLeft(text, left + 188);
        reveal.Rect = new Rect(0, 0, Math.Clamp(extra - 48, 0, text.Width), 160);
        text.Opacity = expansion;
    }
}
