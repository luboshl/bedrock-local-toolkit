using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Threading;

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
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    private static extern int GetPackagePathByFullName(string package, ref uint length, StringBuilder path);

    private static Typeface TitleFont()
    {
        var installed = new Typeface("Minecraftia");
        if (installed.TryGetGlyphTypeface(out _)) return installed;
        // Never resolve a font relative to a process that failed verification.
        // The supported package may still be installed if module loading failed.
        var path = new StringBuilder(32768);
        var length = (uint)path.Capacity;
        if (GetPackagePathByFullName(GameModuleLauncher.ExpectedPackageFullName, ref length, path) == 0)
        {
            var file = Path.Combine(path.ToString(), @"data\fonts\Mojangles.ttf");
            try
            {
                if (File.Exists(file))
                {
                    var family = new FontFamily(new Uri(file).AbsoluteUri + "#Mojangles");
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

    internal static async Task ShowAsync(nint game, bool oldVersion)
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
        try { await ShowClaimedAsync(game, oldVersion); }
        finally { gate.ReleaseMutex(); }
    }

    private static async Task ShowClaimedAsync(nint game, bool oldVersion)
    {
        var window = new Window
        {
            WindowStyle = WindowStyle.None, ResizeMode = ResizeMode.NoResize, AllowsTransparency = true,
            Background = Brushes.Transparent, ShowActivated = false, ShowInTaskbar = false, Topmost = true,
            Focusable = false, IsHitTestVisible = false, WindowStartupLocation = WindowStartupLocation.Manual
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
            string? color = null;
            try { color = IniDocument.Load(Path.Combine(AppContext.BaseDirectory, "bedrock-toolkit.ini")).Get("ClientMenu", "MainColor"); }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or DecoderFallbackException)
            {
                // A missing or unreadable configuration still gets the default banner.
            }
            var viewport = new NoticeArtwork(TitleFont(), VisualTreeHelper.GetDpi(window).PixelsPerDip,
                NoticeArtwork.Accent(color), oldVersion);
            window.Content = viewport;
            var presentation = new NoticePresentation();
            // Rendering precedes composition. Confirm the first readable
            // frame only after WPF has returned from that render pass.
            void AfterRender(Action confirm) => window.Dispatcher.InvokeAsync(confirm, DispatcherPriority.Loaded);
            void Position(double progress)
            {
                var layout = Layout(game, source.CompositionTarget.TransformFromDevice, progress);
                viewport.Position(layout, progress);
                window.Width = layout.Width;
                window.Height = layout.Height;
                window.Left = layout.Left;
                window.Top = layout.Top;
                presentation.Observe(layout, AfterRender);
            }
            Position(0);
            window.Show();
            // Start the slide on a render tick after the initial layout. A
            // delayed first frame must not spend the entry animation unseen.
            var finished = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
            var watch = new Stopwatch();
            var cleared = false;
            void Render(object? sender, EventArgs args)
            {
                // Give WPF a render pass for the transparent endpoint before
                // destroying the layered window and releasing the notice gate.
                if (cleared) { finished.TrySetResult(); return; }
                if (!watch.IsRunning) watch.Start();
                var elapsed = watch.Elapsed.TotalMilliseconds;
                var progress = Math.Clamp(Math.Min(elapsed, 5880 - elapsed) / 440, 0, 1);
                Position(progress);
                cleared = elapsed >= 5880;
            }
            await Dispatcher.Yield(DispatcherPriority.Loaded);
            CompositionTarget.Rendering += Render;
            // Release the cross-copy gate even if composition stops.
            try { await Task.WhenAny(finished.Task, Task.Delay(6300)); }
            finally { CompositionTarget.Rendering -= Render; }
            // A stalled dispatcher can also jump directly to the transparent
            // endpoint and finish normally without displaying the message.
            presentation.RequireShown();
        }
        finally { window.Close(); }
    }
}
