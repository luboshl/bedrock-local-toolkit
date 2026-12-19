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
        Console.WriteLine("ERROR and OLD Version artwork, clipping, alignment and accent tests passed.");
    }

    private static void TestArtwork()
    {
        if (NoticeArtwork.Accent("#ff8800") != Color.FromRgb(255,136,0) ||
            NoticeArtwork.Accent("#00k000") != Color.FromRgb(0,204,255))
            throw new InvalidOperationException("HEX validation failed");
        foreach (var oldVersion in new[] { false, true })
        foreach (var (width, height) in new[] { (960,540), (640,360), (320,720), (1920,1080) })
        foreach (var dpi in new[] { 1.0, 1.5, 2.0 })
        {
            var canvas = new NoticeArtwork(new Typeface("Minecraftia, Segoe UI"), dpi,
                Color.FromRgb(255,136,0), oldVersion);
            VisualTreeHelper.SetRootDpi(canvas, new DpiScale(dpi, dpi));
            var priorWidth = 0;
            foreach (var progress in new[] { 0, .25, .5, .75, 1 })
            {
                var layout = NoticeLayout.At(0, 0, width, height, 1/dpi, 1/dpi, progress);
                canvas.Position(layout, progress);
                var size = new Size(layout.Width, layout.Height);
                canvas.Measure(size);
                canvas.Arrange(new Rect(size));
                canvas.UpdateLayout();
                var w = (int)Math.Ceiling(layout.Width * dpi);
                var h = (int)Math.Ceiling(layout.Height * dpi);
                var bitmap = new RenderTargetBitmap(w, h, dpi * 96, dpi * 96, PixelFormats.Pbgra32);
                bitmap.Render(canvas);
                var pixels = new byte[w * h * 4];
                bitmap.CopyPixels(pixels, 4 * w, 0);
                int left = w, right = -1, red = 0, orange = 0, white = 0;
                for (int i = 0; i < pixels.Length; i += 4)
                {
                    if (pixels[i + 3] < 130) continue;
                    var x = i / 4 % w;
                    left = Math.Min(left, x);
                    right = Math.Max(right, x);
                    if (x < w * .38) continue;
                    var b = pixels[i];
                    var g = pixels[i + 1];
                    var r = pixels[i + 2];
                    if (r > 140 && g < 50 && b < 50) ++red;
                    if (r > 140 && g > 55 && g < 170 && b < 50) ++orange;
                    if (r > 140 && g > 140 && b > 140) ++white;
                }
                if (progress == 0 && right >= 0 || progress > 0 &&
                    (right - left < priorWidth - 2 || Math.Abs(left + right - w) > 4) ||
                    progress == 1 && (red == 0 || white == 0 || orange == 0 || right - left < .77 * w))
                    throw new InvalidOperationException($"Banner {width}x{height} {dpi} {progress} {oldVersion} bounds {left}..{right} ink {red}/{white}/{orange}");
                priorWidth = right - left;
            }
        }
    }
}
#endif
