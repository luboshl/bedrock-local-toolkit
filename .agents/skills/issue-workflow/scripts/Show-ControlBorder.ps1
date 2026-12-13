#requires -Version 7.0
# In a persistent shell, supply -Action or dispose the returned session explicitly.
param([scriptblock]$Action)

$ErrorActionPreference = 'Stop'
if (-not ('Workflow.ControlBorder' -as [type])) {
    Add-Type -AssemblyName System.Windows.Forms
    $references = @(
        'System.Windows.Forms', 'System.Windows.Forms.Primitives', 'System.Drawing.Common',
        'System.Drawing.Primitives', 'System.ComponentModel.Primitives', 'System.Threading.Thread'
    )
    Add-Type -ReferencedAssemblies $references -TypeDefinition @'
using System;
using System.Drawing;
using System.Runtime.InteropServices;
using System.Threading;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace Workflow {
    sealed class Frame : Form {
        protected override bool ShowWithoutActivation { get { return true; } }
        protected override CreateParams CreateParams {
            get {
                var p = base.CreateParams;
                // WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT
                p.ExStyle |= 0x08000000 | 0x80 | 0x80000 | 0x20;
                return p;
            }
        }

        public Frame(Rectangle bounds) {
            FormBorderStyle = FormBorderStyle.None;
            ShowInTaskbar = false;
            StartPosition = FormStartPosition.Manual;
            TopMost = true;
            Bounds = bounds;
            BackColor = Color.FromArgb(0, 144, 255);
            Opacity = 0.96;
            int width = Math.Max(4, bounds.Height / 300);
            Region = new Region(ClientRectangle);
            Region.Exclude(Rectangle.Inflate(ClientRectangle, -width, -width));
        }
    }

    public sealed class ControlBorder : IDisposable {
        [DllImport("user32.dll")]
        static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);

        // Keep painting even while the test thread waits for the game.
        readonly Thread ui;
        readonly TaskCompletionSource<Frame> ready = new TaskCompletionSource<Frame>();
        readonly Frame first;

        public ControlBorder() {
            ui = new Thread(Run) { IsBackground = true };
            ui.SetApartmentState(ApartmentState.STA);
            ui.Start();
            first = ready.Task.GetAwaiter().GetResult();
        }

        void Run() {
            Frame[] frames = null;
            try {
                SetThreadDpiAwarenessContext(new IntPtr(-4)); // Per-monitor DPI aware v2
                var screens = Screen.AllScreens;
                if (screens.Length == 0) throw new InvalidOperationException("No display available.");
                frames = new Frame[screens.Length];
                for (int i = 0; i < screens.Length; i++) {
                    frames[i] = new Frame(screens[i].Bounds);
                    frames[i].Show();
                    frames[i].Update();
                }
                ready.SetResult(frames[0]);
                Application.Run();
            } catch (Exception ex) {
                ready.TrySetException(ex);
            } finally {
                if (frames != null)
                    foreach (var frame in frames) frame?.Dispose();
            }
        }

        public void Dispose() {
            if (!ui.IsAlive) return;
            first.BeginInvoke(new Action(Application.ExitThread));
            ui.Join();
        }
    }
}
'@
}

$session = [Workflow.ControlBorder]::new()
if ($Action) {
    try { & $Action } finally { $session.Dispose() }
} else {
    $session
}
