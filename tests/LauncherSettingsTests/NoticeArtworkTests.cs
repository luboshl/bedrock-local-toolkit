#if WINDOWS
using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using MinecraftClient.Launcher;

internal static class NoticeArtworkTests
{
    internal static void Run()
    {
        Exception? failure = null;
        var thread = new Thread(() =>
        {
            try { TestArtwork(); }
            catch (Exception ex) { failure = ex; }
        });
        thread.SetApartmentState(ApartmentState.STA);
        thread.Start();
        thread.Join();
        if (failure != null) throw new InvalidOperationException("ERROR artwork failed", failure);
        Console.WriteLine("ERROR artwork transparency, clipping, fade and shadow tests passed.");
    }

    private static void TestArtwork()
    {
        foreach (var (width, height, dpi) in new[] { (640, 360, 1.0), (1280, 720, 1.5), (3840, 2036, 2.5) })
        {
            var viewport = new NoticeArtwork(new Typeface("Segoe UI"), dpi);
            foreach (var progress in new[] { 0, .5, 1, .7, .25, 0 })
            {
                var layout = NoticeLayout.At(0, 0, width, height, 1 / dpi, 1 / dpi, progress);
                viewport.Position(layout, progress);
                var size = new Size(layout.Width, layout.Height);
                viewport.Measure(size);
                viewport.Arrange(new Rect(size));
                viewport.UpdateLayout();
                var bitmap = new RenderTargetBitmap((int)Math.Ceiling(size.Width * dpi),
                    (int)Math.Ceiling(size.Height * dpi), 96 * dpi, 96 * dpi, PixelFormats.Pbgra32);
                bitmap.Render(viewport);
                var stride = bitmap.PixelWidth * 4;
                var pixels = new byte[stride * bitmap.PixelHeight];
                bitmap.CopyPixels(pixels, stride, 0);
                var h = dpi * layout.Height / 1.32;
                int Alpha(double x, double y) => pixels[(int)(layout.ArtworkTop * dpi + y * h) * stride +
                    (int)(x * h) * 4 + 3];
                void Expect(bool valid, string detail)
                {
                    if (!valid) throw new InvalidOperationException($"{detail} at {width}x{height}, progress {progress}");
                }

                if (progress == 0)
                {
                    Expect(pixels.All(b => b == 0), "fully dismissed artwork leaves a transparent viewport");
                    continue;
                }
                Expect(Alpha(.01, 1.21) <= 2 && Alpha(4.31, 1.21) <= 2 && Alpha(2.16, 1.30) <= 5,
                    "the outer padding stays clear");
                if (progress < .8)
                    Expect(pixels.Skip((int)(bitmap.PixelHeight * progress * 1.3) * stride).All(b => b == 0),
                        "the lower viewport stays transparent below the moving shadow");
                foreach (var x in new[] { .31, 2.16, 4.01 })
                    Expect(Math.Abs(Alpha(x, 1.21) - progress * 173) < 14,
                        "the displaced shadow spans both rounded ends and the center");
                Expect(Alpha(.17, 1.21) < 30 && Alpha(4.15, 1.21) < 30,
                    "shadow corners follow the rounded silhouette");
                if (progress < .5) continue;
                Expect(Alpha(.45, .90) >= 25 * progress && Alpha(.45, .90) <= 80 * progress,
                    "the panel remains translucent during the fade");
                var peak = pixels.Where((_, i) => i % 4 == 3).Max();
                Expect(Math.Abs(peak - progress * 255) < 10, "white lettering fades with the panel and shadow");
            }
        }
    }
}
#endif
