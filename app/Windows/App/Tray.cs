using System.Runtime.InteropServices;
using Microsoft.Graphics.Canvas;
using Microsoft.Graphics.Canvas.Geometry;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Animation;
using Microsoft.Win32;
using Windows.Graphics;
using static EasyNetworkedAudio.Texts;

namespace EasyNetworkedAudio;

/// The same picture and the same rows as the window, in small.
public sealed class Panel {
    public readonly StackPanel View; private readonly Studio studio; private readonly Stage stage; private readonly StateChip chip = new(); private readonly Button pause; private readonly TextBlock sending, receiving; private readonly Border sends, receives; private readonly Rows<SendRoute> sendRows; private readonly Rows<ReceiveStatus> receiveRows; private readonly ModePicker mode; private readonly Grid delay; private readonly Problem problem = new();
    public Panel(Studio studio, Action open, Action settings, Action add) {
        this.studio = studio; stage = new(studio, true, add); mode = new(studio) { Width = 244 }; pause = Ui.Tool(Glyph.Pause, Tr("Pause all sound"), () => studio.Edit(s => s.Paused = !s.Paused), 14);
        var name = Ui.Text("EasyNetworkedAudio", Ui.Body, null, true); StackPanel from = new() { Spacing = 10 }, to = new() { Spacing = 10 }; sendRows = new(from, r => r.Id.ToString(), k => { var r = new SendRow(studio, int.Parse(k), true); return (r.View, _ => r.Update()); }, true); receiveRows = new(to, r => r.Id, k => { var r = new ReceiveRow(studio, k, true); return (r.View, r.Update); }, true);
        TextBlock Title(string text) { var t = Ui.Text(text, Ui.Label, T.Secondary, true); t.Margin = new(2, 4, 0, -2); return t; } sending = Title(Tr("Send")); receiving = Title(Tr("Receive")); Border Well(UIElement e) => Ui.Box(e, 12, T.Well); sends = Well(from); receives = Well(to);
        var label = Ui.Text(Tr("Delay"), Ui.Label, T.Secondary); delay = Ui.Row(8, label, label, mode); var all = Ui.Push(Tr("Open EasyNetworkedAudio"), open); all.HorizontalAlignment = HorizontalAlignment.Left;
        var foot = Ui.Row(2, all, all, Ui.Tool("\uE713", Tr("Settings"), settings), Ui.Tool("\uE7E8", Tr("Quit"), App.Quit)); foot.Margin = new(0, 2, 0, 0);
        View = Ui.Column(8, Ui.Row(4, name, name, chip, pause), Well(stage), sending, sends, receiving, receives, delay, problem, foot); View.Padding = new(14, 12, 14, 14);
    }
    public bool Visible { set => stage.Visible = value; } public Stage Stage => stage;
    public void Update() {
        var s = studio.Settings; var some = s.Peers.Count > 0; chip.Update(studio); stage.Update(); pause.Show(some); ((FontIcon)pause.Content).Glyph = s.Paused ? Glyph.Play : Glyph.Pause; pause.Named(s.Paused ? Tr("Resume all sound") : Tr("Pause all sound"));
        sendRows.Update(s.Sends); receiveRows.Update(studio.Status.Receives); foreach (var e in new UIElement[] { sending, sends }) e.Show(some && s.Sends.Count > 0); foreach (var e in new UIElement[] { receiving, receives }) e.Show(some && studio.Status.Receives.Count > 0);
        delay.Show(some); mode.Update(); problem.Show(studio.Status.NetworkError is { } e2 ? Reported(e2) : null);
    }
}

/// A borderless window that rises out of the taskbar next to our icon and leaves when something else gets the focus.
public sealed class TrayWindow : FittingWindow {
    private readonly Func<RectInt32> icon; public long LeftAt { get; private set; } = -10_000;
    public TrayWindow(FrameworkElement body, double width, string title, Func<RectInt32> icon) : base(body, width, title, flyout: true) {
        this.icon = icon; Activated += (_, e) => { if (e.WindowActivationState == WindowActivationState.Deactivated) Leave(); }; var out_ = new KeyboardAccelerator { Key = Windows.System.VirtualKey.Escape }; out_.Invoked += (_, e) => { e.Handled = true; Leave(); }; Root.KeyboardAccelerators.Add(out_); Root.KeyboardAcceleratorPlacementMode = KeyboardAcceleratorPlacementMode.Hidden;
        body.RenderTransform = new TranslateTransform();
    }
    public void Leave() { if (!AppWindow.IsVisible) return; LeftAt = Environment.TickCount64; AppWindow.Hide(); }
    public void Rise() {
        Present(); if (!T.Moves) return; var s = new Storyboard(); void Move(DependencyObject what, string property, double from, double to) { var a = new DoubleAnimation { From = from, To = to, Duration = TimeSpan.FromMilliseconds(220), EasingFunction = new CubicEase { EasingMode = EasingMode.EaseOut } }; Storyboard.SetTarget(a, what); Storyboard.SetTargetProperty(a, property); s.Children.Add(a); }
        Move(Body.RenderTransform, "Y", 28, 0); Move(Body, "Opacity", 0, 1); s.Begin();
    }
    protected override void Placed(RectInt32 area, bool first) {
        var at = icon(); var s = AppWindow.Size; var gap = (int)(12 * GetDpiForWindow(Handle) / 96.0); area = DisplayArea.GetFromRect(at, DisplayAreaFallback.Nearest).WorkArea;
        var x = Math.Clamp(at.X + at.Width / 2 - s.Width / 2, area.X + gap, Math.Max(area.X + gap, area.X + area.Width - s.Width - gap)); var y = at.Y + at.Height / 2 > area.Y + area.Height / 2 ? area.Y + area.Height - s.Height - gap : area.Y + gap; AppWindow.Move(new(x, y));
    }
}

/// Our icon next to the clock. Three bars, with an arrow while sound runs, as in the Mac's menu bar.
public sealed unsafe class Tray : IDisposable {
    private const int Call = 0x8001; private static Tray? me; private readonly nint window; private readonly uint restarted; private readonly Action click, menu; private nint image; private (bool, bool, bool, int)? drawn; private string tip = "";
    public Tray(Action click, Action menu) {
        me = this; this.click = click; this.menu = menu; fixed (char* name = "EasyNetworkedAudio.Tray") {
            var c = new WindowClass { Size = (uint)sizeof(WindowClass), Proc = &Heard, Instance = GetModuleHandleW(null), Name = name }; RegisterClassExW(&c); window = CreateWindowExW(0, name, name, 0, 0, 0, 0, 0, 0, 0, c.Instance, 0);
        }
        restarted = RegisterWindowMessageW("TaskbarCreated"); Update(false, false, true);
    }
    public void Update(bool live, bool paused, bool force = false) {
        using var k = Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Themes\Personalize"); var bright = k?.GetValue("SystemUsesLightTheme") is 1; var size = GetSystemMetricsForDpi(49, GetDpiForSystem()); var now = (live, paused, bright, size); if (!force && now == drawn) return; drawn = now;
        var old = image; image = Icon(Draw(live, paused, size), size, bright); tip = "EasyNetworkedAudio" + (paused ? " – " + Tr("Paused") : live ? " – " + Tr("Live") : ""); if (!Tell(1)) { Tell(0); Tell(4); } if (old != 0) DestroyIcon(old);
    }
    public RectInt32 Place { get { var i = new IconId { Size = (uint)sizeof(IconId), Window = window, Id = 1 }; Rect r; if (Shell_NotifyIconGetRect(&i, &r) != 0) { Point p; GetCursorPos(&p); return new(p.X, p.Y, 1, 1); } return new(r.Left, r.Top, r.Right - r.Left, r.Bottom - r.Top); } }
    public void Dispose() { Tell(2); DestroyWindow(window); }
    private bool Tell(uint what) { var d = new IconData { Size = (uint)sizeof(IconData), Window = window, Id = 1, Flags = 1 | 2 | 4 | 0x80, Message = Call, Icon = image, Version = 4 }; tip.AsSpan().CopyTo(new Span<char>(d.Tip, 127)); return Shell_NotifyIconW(what, &d) != 0; }

    public static byte[] Draw(bool live, bool paused, int size) {
        using var to = new CanvasRenderTarget(CanvasDevice.GetSharedDevice(), size, size, 96); var white = Microsoft.UI.Colors.White; var round = new CanvasStrokeStyle { StartCap = CanvasCapStyle.Round, EndCap = CanvasCapStyle.Round, LineJoin = CanvasLineJoin.Round };
        using (var d = to.CreateDrawingSession()) {
            d.Clear(Microsoft.UI.Colors.Transparent); d.Transform = System.Numerics.Matrix3x2.CreateScale(size / 19f) * System.Numerics.Matrix3x2.CreateTranslation(-size * 0.06f, size * 0.079f); using var fade = d.CreateLayer(paused ? 0.55f : 1);
            foreach (var (x, h) in new[] { (2f, 5.5f), (5.5f, 12f), (9f, 7.5f) }) d.FillRoundedRectangle(x, 8 - h / 2, 2.1f, h, 1.05f, 1.05f, white);
            if (live) { d.DrawLine(13.2f, 8, 18.6f, 8, white, 1.8f, round); d.DrawLine(16, 5.2f, 18.8f, 8, white, 1.8f, round); d.DrawLine(16, 10.8f, 18.8f, 8, white, 1.8f, round); }
            else if (paused) { d.DrawLine(14.4f, 5.2f, 14.4f, 10.8f, white, 1.8f, round); d.DrawLine(17.8f, 5.2f, 17.8f, 10.8f, white, 1.8f, round); }
            else d.FillCircle(15.8f, 8, 1.8f, white);
        }
        return to.GetPixelBytes();
    }
    private static nint Icon(byte[] pixels, int size, bool black) {
        for (var i = 0; i < pixels.Length; i += 4) pixels[i] = pixels[i + 1] = pixels[i + 2] = black ? (byte)0 : (byte)255; var mask = new byte[size * size / 8 + size * 4]; fixed (byte* p = pixels, m = mask) { var info = new IconInfo { IsIcon = 1, Mask = CreateBitmap(size, size, 1, 1, m), Colour = CreateBitmap(size, size, 1, 32, p) }; var icon = CreateIconIndirect(&info); DeleteObject(info.Mask); DeleteObject(info.Colour); return icon; }
    }
    [UnmanagedCallersOnly] private static nint Heard(nint window, uint message, nint w, nint l) {
        if (me is { } t) {
            if (message == t.restarted && t.restarted != 0) { t.Tell(0); t.Tell(4); }
            else if (message == Call) switch ((int)l & 0xffff) { case 0x400: case 0x401: t.click(); break; case 0x7b: t.menu(); break; } // chosen by mouse, by keyboard; context menu
            else if (message is 0x1a or 0x2e0 && t.drawn is { } d) t.Update(d.Item1, d.Item2); // the taskbar's colour or the scaling may have changed
        }
        return DefWindowProcW(window, message, w, l);
    }

    [StructLayout(LayoutKind.Sequential)] private struct WindowClass { public uint Size, Style; public delegate* unmanaged<nint, uint, nint, nint, nint> Proc; public int ClassExtra, WindowExtra; public nint Instance, Icon, Cursor, Background; public char* Menu, Name; public nint Small; }
    [StructLayout(LayoutKind.Sequential)] private struct IconData { public uint Size; public nint Window; public uint Id, Flags, Message; public nint Icon; public fixed char Tip[128]; public uint State, StateMask; public fixed char Info[256]; public uint Version; public fixed char Title[64]; public uint InfoFlags; public Guid Guid; public nint Balloon; }
    [StructLayout(LayoutKind.Sequential)] private struct IconId { public uint Size; public nint Window; public uint Id; public Guid Guid; }
    [StructLayout(LayoutKind.Sequential)] private struct IconInfo { public int IsIcon; public uint X, Y; public nint Mask, Colour; }
    [StructLayout(LayoutKind.Sequential)] private struct Rect { public int Left, Top, Right, Bottom; }
    [StructLayout(LayoutKind.Sequential)] private struct Point { public int X, Y; }
    [DllImport("shell32")] private static extern int Shell_NotifyIconW(uint what, IconData* data); [DllImport("shell32")] private static extern int Shell_NotifyIconGetRect(IconId* id, Rect* to);
    [DllImport("user32")] private static extern ushort RegisterClassExW(WindowClass* c); [DllImport("user32")] private static extern nint CreateWindowExW(uint more, char* type, char* title, uint style, int x, int y, int w, int h, nint parent, nint menu, nint instance, nint param);
    [DllImport("user32")] private static extern nint DefWindowProcW(nint window, uint message, nint w, nint l); [DllImport("user32")] private static extern int DestroyWindow(nint window); [DllImport("user32", CharSet = CharSet.Unicode)] private static extern uint RegisterWindowMessageW(string name);
    [DllImport("user32")] private static extern int GetCursorPos(Point* to); [DllImport("user32")] private static extern int GetSystemMetricsForDpi(int what, uint dpi); [DllImport("user32")] private static extern uint GetDpiForSystem(); [DllImport("user32")] private static extern nint CreateIconIndirect(IconInfo* info); [DllImport("user32")] private static extern int DestroyIcon(nint icon);
    [DllImport("gdi32")] private static extern nint CreateBitmap(int w, int h, uint planes, uint bits, byte* from); [DllImport("gdi32")] private static extern int DeleteObject(nint what); [DllImport("kernel32", CharSet = CharSet.Unicode)] private static extern nint GetModuleHandleW(string? name);
}
