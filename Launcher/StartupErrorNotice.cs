using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Effects;

namespace MinecraftClient.Launcher;

// Keep the failure path independent of the DLL and of the game's graphics device.
internal static class StartupErrorNotice
{
    [StructLayout(LayoutKind.Sequential)]
    private struct Bounds { public int Left, Top, Right, Bottom; }

    [DllImport("user32.dll")] private static extern bool GetClientRect(nint window, out Bounds bounds);
    [DllImport("user32.dll")] private static extern bool ClientToScreen(nint window, ref System.Drawing.Point point);
    [DllImport("user32.dll")] private static extern bool IsIconic(nint window);
    [DllImport("user32.dll")] private static extern nint GetWindowLongPtrW(nint window, int index);
    [DllImport("user32.dll")] private static extern nint SetWindowLongPtrW(nint window, int index, nint value);
    [DllImport("dwmapi.dll")] private static extern int DwmSetWindowAttribute(nint window, int attribute, ref int value, int size);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    private static extern int GetPackagePathByFullName(string package, ref uint length, StringBuilder path);

    private static Typeface TitleFont()
    {
        // Never resolve a font relative to a process that failed verification.
        // The supported package may still be installed if module loading failed.
        var path = new StringBuilder(32768);
        var length = (uint)path.Capacity;
        if (GetPackagePathByFullName(GameModuleLauncher.ExpectedPackageFullName, ref length, path) == 0)
        {
            var file = Path.Combine(path.ToString(), @"data\resource_packs\vanilla\font\minecraft-ten.ttf");
            try
            {
                if (File.Exists(file))
                {
                    var family = new FontFamily(new Uri(file).AbsoluteUri + "#Minecraft Ten");
                    var font = new Typeface(family, FontStyles.Normal, FontWeights.Normal, FontStretches.Normal);
                    if (font.TryGetGlyphTypeface(out _)) return font;
                }
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
                // Incomplete installations may be the reason we are showing ERROR.
            }
        }
        return new Typeface("Minecraftia, Segoe UI Bold");
    }

    private static NoticeLayout Layout(nint game, Matrix toDip, double progress)
    {
        var origin = new System.Drawing.Point();
        if (game != 0 && !IsIconic(game) && GetClientRect(game, out var client) &&
            client.Right >= 120 && client.Bottom >= 120 && ClientToScreen(game, ref origin))
        {
            return NoticeLayout.At(origin.X, origin.Y, client.Right, client.Bottom,
                toDip.M11, toDip.M22, progress);
        }
        return NoticeLayout.At(0, 0, SystemParameters.PrimaryScreenWidth / toDip.M11,
            SystemParameters.PrimaryScreenHeight / toDip.M22, toDip.M11, toDip.M22, progress);
    }

    internal static async Task ShowAsync(nint game)
    {
        // The WPF dispatcher owns the claim across the entire animation.
        // Keep the dispatcher responsive while an in-game banner finishes.
        using var gate = new Mutex(false, StartupFailure.NoticeGate);
        var clock = Stopwatch.StartNew();
        while (!StartupFailure.TryClaim(gate))
        {
            if (clock.Elapsed >= TimeSpan.FromSeconds(8))
                throw new TimeoutException("The startup notice could not be displayed in time.");
            await Task.Delay(20);
        }
        try { await ShowClaimedAsync(game); }
        finally { gate.ReleaseMutex(); }
    }

    private static async Task ShowClaimedAsync(nint game)
    {
        var window = new Window
        {
            WindowStyle = WindowStyle.None, ResizeMode = ResizeMode.NoResize, AllowsTransparency = true,
            Background = Brushes.Transparent, ShowActivated = false, ShowInTaskbar = false, Topmost = true,
            Focusable = false, IsHitTestVisible = false, Opacity = 0, WindowStartupLocation = WindowStartupLocation.Manual
        };
        try
        {
            var handle = new WindowInteropHelper(window).EnsureHandle();
            const int extendedStyle = -20, transparent = 0x20, toolWindow = 0x80, noActivate = 0x08000000;
            var styles = GetWindowLongPtrW(handle, extendedStyle);
            SetWindowLongPtrW(handle, extendedStyle, styles | transparent | toolWindow | noActivate);
            if ((GetWindowLongPtrW(handle, extendedStyle) & (transparent | noActivate)) != (transparent | noActivate))
                throw new InvalidOperationException("Could not make the error notice click-through.");

            var source = HwndSource.FromHwnd(handle);
            var artwork = new Viewbox();
            var viewport = new Canvas { ClipToBounds = true };
            viewport.Children.Add(artwork);
            window.Content = viewport;
            void Position(double progress)
            {
                var layout = Layout(game, source.CompositionTarget.TransformFromDevice, progress);
                artwork.Width = layout.Width;
                artwork.Height = layout.ArtworkHeight;
                Canvas.SetTop(artwork, layout.ArtworkTop);
                window.Width = layout.Width;
                window.Height = layout.Height;
                window.Left = layout.Left;
                window.Top = layout.Top;
            }
            Position(0);
            // Scale one set of vector geometry as the client moves or resizes.
            const double h = 200;
            var panel = new Grid { Width = 4 * h, Height = h, Margin = new Thickness(.16 * h) };
            var shape = new RectangleGeometry(new Rect(0, 0, 4 * h, h), .2 * h, .2 * h);
            var shadow = new RectangleGeometry(new Rect(0, .106 * h, 4 * h, h), .2 * h, .2 * h);
            panel.Children.Add(new System.Windows.Shapes.Path
            {
                Data = new CombinedGeometry(GeometryCombineMode.Exclude, shadow, shape),
                Fill = new SolidColorBrush(Color.FromArgb(173, 0, 0, 0))
            });
            panel.Children.Add(new System.Windows.Shapes.Path
            {
                Data = shape, Fill = new SolidColorBrush(Color.FromArgb(32, 255, 255, 255)),
                Effect = new DropShadowEffect { BlurRadius = h * .14, Opacity = .85, ShadowDepth = 0 }
            });
            var text = new FormattedText("ERROR", System.Globalization.CultureInfo.InvariantCulture,
                FlowDirection.LeftToRight, TitleFont(),
                120, Brushes.White, VisualTreeHelper.GetDpi(window).PixelsPerDip);
            panel.Children.Add(new System.Windows.Shapes.Path
            {
                Data = text.BuildGeometry(new Point()), Fill = Brushes.White, Stretch = Stretch.Uniform,
                Height = h * .46, HorizontalAlignment = HorizontalAlignment.Center,
                VerticalAlignment = VerticalAlignment.Center,
                Effect = new DropShadowEffect { BlurRadius = h * .08, Opacity = .65, ShadowDepth = 0 }
            });
            artwork.Child = panel;
            window.Show();
            // Ask DWM for the transient window backdrop where available. The
            // rounded translucent panel and shadow also work without composition.
            int backdrop = 3;
            _ = DwmSetWindowAttribute(handle, 38, ref backdrop, sizeof(int));
            var watch = Stopwatch.StartNew();
            void Render(object? sender, EventArgs args)
            {
                var elapsed = watch.Elapsed.TotalMilliseconds;
                var t = Math.Clamp(Math.Min(elapsed, 5440 - elapsed) / 220, 0, 1);
                var progress = 1 - Math.Pow(1 - t, 3);
                window.Opacity = progress;
                Position(progress);
            }
            CompositionTarget.Rendering += Render;
            try { await Task.Delay(5440); }
            finally { CompositionTarget.Rendering -= Render; }
        }
        finally { window.Close(); }
    }
}
