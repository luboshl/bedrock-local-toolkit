using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Imaging;

// Exercise the actual WPF notice with a synthetic host window. Never invoke
// the application entry point, activate Minecraft or capture desktop pixels.
internal static class NoticeTest
{
    [StructLayout(LayoutKind.Sequential)]
    private struct Bounds { public int Left, Top, Right, Bottom; }

    [DllImport("kernel32.dll")] private static extern uint GetCurrentThreadId();
    [DllImport("user32.dll")] private static extern nint GetThreadDesktop(uint id);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern bool GetUserObjectInformationW(nint handle, int index, StringBuilder name, int bytes, out int used);
    [DllImport("user32.dll")] private static extern bool GetWindowRect(nint handle, out Bounds bounds);
    [DllImport("user32.dll")] private static extern nint GetWindowLongPtrW(nint handle, int index);
    [DllImport("user32.dll")] private static extern bool SetWindowPos(nint handle, nint after,
        int x, int y, int width, int height, uint flags);

    [STAThread]
    private static int Main(string[] args)
    {
        var name = new StringBuilder(256);
        if (args.Length != 3 || !Guid.TryParse(args[2], out _) ||
            !GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), 2, name, 512, out _) ||
            name.ToString() != args[2])
        {
            Console.Error.WriteLine("Run this test through isolated.py error on an inactive desktop.");
            return 1;
        }

        var app = new Application { ShutdownMode = ShutdownMode.OnExplicitShutdown };
        app.Startup += async (_, _) =>
        {
            try
            {
                await Exercise(args[0], args[1]);
                if (app.Windows.Count != 0) throw new InvalidOperationException("The notice did not close.");
                Console.WriteLine("Launcher ERROR placement, window styles and dismissal passed.");
                app.Shutdown(0);
            }
            catch (Exception ex)
            {
                Console.Error.WriteLine(ex);
                app.Shutdown(1);
            }
        };
        return app.Run();
    }

    private static async Task Exercise(string assemblyPath, string imagePath)
    {
        var method = Assembly.LoadFrom(assemblyPath).GetType("MinecraftClient.Launcher.StartupErrorNotice")
            ?.GetMethod("ShowAsync", BindingFlags.NonPublic | BindingFlags.Static)
            ?? throw new InvalidOperationException("This launcher build does not provide the WPF startup notice.");

        var host = new Window
        {
            WindowStyle = WindowStyle.None, ResizeMode = ResizeMode.NoResize,
            ShowActivated = false, ShowInTaskbar = false, Width = 600, Height = 400
        };
        host.Show();
        var handle = new WindowInteropHelper(host).Handle;
        Task? running = null;
        foreach (var (x, y, width, height) in new[] {
            (50, 45, 960, 540), (160, 115, 1280, 720), (280, 40, 640, 360), (80, 70, 1024, 680), (90, 40, 480, 800) })
        {
            const uint noZOrderOrActivation = 0x14;
            if (!SetWindowPos(handle, 0, x, y, width, height, noZOrderOrActivation))
                throw new InvalidOperationException("Failed to move the synthetic host.");
            var first = running is null;
            running ??= (Task)method.Invoke(null, method.GetParameters().Length == 1 ? [handle] : [handle, false])!;
            await Task.Delay(first ? 750 : 425);
            if (running.IsFaulted) await running;
            var notice = Application.Current.Windows.OfType<Window>().Single(window => window != host);
            CheckPlacement(handle, notice, method.GetParameters().Length == 2);
            if (first)
            {
                var dpi = VisualTreeHelper.GetDpi(notice);
                var bitmap = new RenderTargetBitmap((int)Math.Ceiling(notice.ActualWidth * dpi.DpiScaleX),
                    (int)Math.Ceiling(notice.ActualHeight * dpi.DpiScaleY),
                    dpi.PixelsPerInchX, dpi.PixelsPerInchY, PixelFormats.Pbgra32);
                bitmap.Render(notice);
                var png = new PngBitmapEncoder();
                png.Frames.Add(BitmapFrame.Create(bitmap));
                using var output = File.Create(imagePath);
                png.Save(output);
            }
        }
        await running!.WaitAsync(TimeSpan.FromSeconds(10));
        host.Close();
    }

    private static void CheckPlacement(nint host, Window notice, bool capsule)
    {
        var handle = new WindowInteropHelper(notice).Handle;
        const int noActivateAndTransparent = 0x08000020;
        if (!notice.IsVisible || notice.IsActive || notice.Opacity != 1 ||
            (GetWindowLongPtrW(handle, -20) & noActivateAndTransparent) != noActivateAndTransparent ||
            !GetWindowRect(handle, out var panel) || !GetWindowRect(host, out var area))
            throw new InvalidOperationException("Expected a visible, inactive, click-through notice.");

        var w = area.Right - area.Left;
        var h = area.Bottom - area.Top;
        var aspect = notice.Content.GetType().GetProperty("Aspect", BindingFlags.Instance | BindingFlags.NonPublic)
            ?.GetValue(notice.Content) as double? ?? 3.06;
        var size = capsule ? Math.Min(h * .135, w * .92 / aspect) : Math.Min(Math.Max(36, h * .068), Math.Min(h * .14, w * .18));
        var dx = (panel.Left + panel.Right - area.Left - area.Right) / 2.0;
        var dy = panel.Top - area.Top - (capsule ? .08 : .24) * size;
        var dw = panel.Right - panel.Left - (capsule ? aspect : 4.32) * size;
        var dh = panel.Bottom - panel.Top - 1.32 * size;
        Console.WriteLine($"{w}x{h} pixel errors: center={dx:F2}, top={dy:F2}, width={dw:F2}, height={dh:F2}");
        if (new[] { dx, dy, dw, dh }.Any(delta => Math.Abs(delta) > 2))
            throw new InvalidOperationException("ERROR does not follow the host rectangle.");
    }
}
