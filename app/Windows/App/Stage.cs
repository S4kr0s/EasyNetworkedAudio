using System.Numerics;
using System.Runtime.InteropServices.WindowsRuntime;
using Microsoft.Graphics.Canvas;
using Microsoft.Graphics.Canvas.Geometry;
using Microsoft.Graphics.Canvas.UI.Xaml;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Windows.UI;
using static EasyNetworkedAudio.Texts;

namespace EasyNetworkedAudio;

/// This computer, its peers, and a cable for each direction. A cable swings with the sound that runs through it, towards the arrow. Same measures and motion as Stage.swift.
public sealed partial class Stage : Grid {
    private readonly Studio studio; private readonly bool compact; private readonly CanvasControl cables = new() { ClearColor = Microsoft.UI.Colors.Transparent }; private readonly Border left = new() { VerticalAlignment = VerticalAlignment.Center };
    private readonly StackPanel far = new() { VerticalAlignment = VerticalAlignment.Center }; private readonly Rows<PeerStatus> rows; private readonly FrameworkElement empty; private bool moving, visible; private string shape = "";
    private double Row => compact ? 48 : studio.Settings.Peers.Count > 3 ? 64 : studio.Settings.Peers.Count > 1 ? 78 : 100;

    public static string Drawing(string kind, string os = "macos") => kind switch {
        "laptop" => "M7.5,7 H24.5 A2,2 0 0 1 26.5,9 V21 H5.5 V9 A2,2 0 0 1 7.5,7 Z M2.5,24.5 H29.5",
        "mini" => "M6,11 H26 A3,3 0 0 1 29,14 V19 A3,3 0 0 1 26,22 H6 A3,3 0 0 1 3,19 V14 A3,3 0 0 1 6,11 Z M8,15.2 V17.8 M11.5,15.2 V17.8 M20.5,16.5 H20.6 M24.5,16.5 H24.6",
        "studio" => "M8,7 H24 A3,3 0 0 1 27,10 V22 A3,3 0 0 1 24,25 H8 A3,3 0 0 1 5,22 V10 A3,3 0 0 1 8,7 Z M9.5,19.5 V21 M13,19.5 V21 M18.5,20.2 H22.5",
        _ when os == "windows" => "M4.5,7 H17.5 A2,2 0 0 1 19.5,9 V17.5 A2,2 0 0 1 17.5,19.5 H4.5 A2,2 0 0 1 2.5,17.5 V9 A2,2 0 0 1 4.5,7 Z M11,19.5 V25 M7,25 H15 M24.5,5 H28 A1.5,1.5 0 0 1 29.5,6.5 V23.5 A1.5,1.5 0 0 1 28,25 H24.5 A1.5,1.5 0 0 1 23,23.5 V6.5 A1.5,1.5 0 0 1 24.5,5 Z M26.2,9 H26.3",
        _ => "M6,5.5 H26 A2,2 0 0 1 28,7.5 V19.5 A2,2 0 0 1 26,21.5 H6 A2,2 0 0 1 4,19.5 V7.5 A2,2 0 0 1 6,5.5 Z M16,21.5 V26.5 M11,26.5 H21"
    };

    public Stage(Studio studio, bool compact, Action add) {
        this.studio = studio; this.compact = compact; var plus = Ui.Row(8, null, Ui.Symbol("\uE710", compact ? 12 : 14, T.Accent), Ui.Text(Tr("Add a computer"), compact ? Ui.Label : Ui.Body, T.Accent, true)); plus.HorizontalAlignment = HorizontalAlignment.Center;
        var frame = new Microsoft.UI.Xaml.Shapes.Rectangle { Stroke = T.HairlineStrong, StrokeDashArray = [4, 3], RadiusX = 6, RadiusY = 6 }; var button = Ui.Quiet(plus, add); button.Background = T.Clear; button.HorizontalAlignment = HorizontalAlignment.Stretch; button.VerticalAlignment = VerticalAlignment.Stretch; button.HorizontalContentAlignment = HorizontalAlignment.Center;
        empty = new Grid { Height = compact ? 40 : 60, VerticalAlignment = VerticalAlignment.Center, Children = { frame, button.Named(Tr("Add a computer"), false) } };
        rows = new(far, p => p.Id, There); ColumnSpacing = compact ? 6 : 12; Children.Add(left); Children.Add(cables); Children.Add(far); Children.Add(empty); SetColumn(cables, 1); SetColumn(far, 2); SetColumn(empty, 2);
        foreach (var w in new[] { new GridLength(compact ? 40 : 128), new GridLength(1, GridUnitType.Star), new GridLength(compact ? 140 : 204) }) ColumnDefinitions.Add(new() { Width = w });
        cables.Draw += (_, a) => Draw(a.DrawingSession, new((float)cables.ActualWidth, (float)cables.ActualHeight)); 
        this.WhileLoaded(() => T.Changed += cables.Invalidate, () => { Moving = false; T.Changed -= cables.Invalidate; });
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetAccessibilityView(cables, Microsoft.UI.Xaml.Automation.Peers.AccessibilityView.Raw);
    }
    /// For pictures that are larger than the screen shows them.
    public float Sharpness { set => cables.DpiScale = value; }
    /// Whether the window can be seen. Nothing is drawn otherwise.
    public bool Visible { set { visible = value; Moving = visible && studio.Live && T.Moves && studio.Waves.Demo == null; cables.Invalidate(); } }
    private bool Moving { set { if (moving == value) return; moving = value; if (value) CompositionTarget.Rendering += Frame; else CompositionTarget.Rendering -= Frame; } }
    private void Frame(object? sender, object e) => cables.Invalidate();

    public void Update() {
        var peers = studio.Peers; cables.Height = Row * Math.Max(1, peers.Count); empty.Show(peers.Count == 0); far.Show(peers.Count > 0); ColumnDefinitions[2].Width = new(compact ? (peers.Count == 0 ? 170 : 140) : 204);
        var now = studio.Kind + studio.Name; if (shape != now) {
            shape = now; var icon = Ui.Drawing(Drawing(studio.Kind, "windows"), compact ? 28 : 46, T.Ink);
            if (compact) left.Child = icon.Named(studio.Name); else { var name = Ui.Text(studio.Name, Ui.Body, null, true); var here = Ui.Text(Tr("This computer"), Ui.Label, T.Secondary); foreach (var t in new[] { name, here }) t.HorizontalAlignment = HorizontalAlignment.Center; ToolTipService.SetToolTip(name, studio.Name); left.Child = Ui.Column(2, icon, name, here); }
        }
        rows.Update(peers); Visible = visible;
    }

    private (FrameworkElement, Action<PeerStatus>) There(string id) {
        Viewbox? icon = null; var holder = new Border { Width = compact ? 26 : 36 }; var name = Ui.Text("", compact ? Ui.Label : Ui.Body, null, true); var below = Ui.Text("", compact ? Ui.Label : Ui.Body, T.Live, true); var wifi = Ui.Symbol("\uE701", 14, T.Secondary).Named(Tr("Over Wi-Fi. A network cable makes the delay shorter and steadier."));
        var words = Ui.Column(compact ? 0 : 1, name, below); words.VerticalAlignment = VerticalAlignment.Center; var row = Ui.Row(compact ? 8 : 12, words, holder, words, wifi); string drawn = "";
        return (row, p => {
            row.Height = Row; var look = p.State.Kind + p.State.Os; if (drawn != look) { drawn = look; holder.Child = icon = Ui.Drawing(Drawing(p.State.Kind, p.State.Os), compact ? 24 : 34, T.Ink); } icon!.Opacity = p.Online ? 1 : 0.45;
            name.Say(p.Name); name.Foreground = p.Online ? T.Ink : T.Secondary; var ms = studio.Latency(p); below.Say(ms is { } v ? Tr("%.1f ms", v) : p.Online ? Tr("Connected") : Tr("Not reachable"));
            below.Foreground = ms != null ? T.Live : T.Secondary; below.FontSize = ms != null && !compact ? Ui.Body : Ui.Label; below.FontWeight = ms != null ? Microsoft.UI.Text.FontWeights.SemiBold : Microsoft.UI.Text.FontWeights.Normal; ToolTipService.SetToolTip(below, ms != null ? Tr("From the sound on one computer to the sound on the other.") : null);
            wifi.Show(!compact && p is { Online: true, Wireless: true });
        });
    }

    // ---- The cables

    private readonly record struct Cable(Vector2 A, Vector2 B, Vector2 C, Vector2 D) {
        public static Cable Between(Vector2 a, Vector2 d) { var k = (d.X - a.X) * 0.5f; return new(a, a with { X = a.X + k }, d with { X = d.X - k }, d); }
        public float Length => Vector2.Distance(A, D);
        public (Vector2 Point, Vector2 Normal) At(float t) {
            var u = 1 - t; var p = u * u * u * A + 3 * u * u * t * B + 3 * u * t * t * C + t * t * t * D; var v = 3 * u * u * (B - A) + 6 * u * t * (C - B) + 3 * t * t * (D - C); var n = Math.Max(0.001f, v.Length()); return (p, new(-v.Y / n, v.X / n));
        }
    }
    private static readonly CanvasStrokeStyle round = new() { StartCap = CanvasCapStyle.Round, EndCap = CanvasCapStyle.Round, LineJoin = CanvasLineJoin.Round }, dots = new() { StartCap = CanvasCapStyle.Round, EndCap = CanvasCapStyle.Round, DashCap = CanvasCapStyle.Round, CustomDashStyle = [0.5f, 4f] };
    private static readonly (float Wave, double Speed, float Size, double Alpha, float Width)[] strings = [(46, 2.1, -0.55f, 0.28, 1), (31, 2.7, 0.75f, 0.45, 1.1f), (22, 3.3, 1, 1, 1.6f)];
    private static Color Faint(Color c, double alpha) => Color.FromArgb((byte)(c.A * alpha), c.R, c.G, c.B);

    private void Draw(CanvasDrawingSession to, Vector2 size) {
        var peers = studio.Peers; var now = studio.Waves.Demo ?? Waves.Now; var row = (float)Row; if (size.X < 40) return;
        if (peers.Count == 0) { Line(to, Cable.Between(new(1, size.Y / 2), new(size.X - 1, size.Y / 2)), T.HairlineStrong.Color, dots); return; }
        for (var i = 0; i < peers.Count; i++) {
            var p = peers[i]; float there = row * (i + 0.5f), spread = Math.Min(24, size.Y * 0.7f / peers.Count), here = size.Y / 2 + (i - (peers.Count - 1) / 2f) * spread, gap = compact ? 7 : peers.Count > 1 ? 11 : 17, half = peers.Count > 1 ? gap * 0.55f : gap;
            var sends = studio.Settings.Sends.Where(s => s.Targets.Contains(p.Id) && studio.Running(s.Id)).Select(s => $"send {s.Id}").ToList(); var receives = studio.Status.Receives.Where(r => r.Peer == p.Id && r.Running).Select(r => r.Id).ToList();
            Draw(to, Cable.Between(new(3, here - half), new(size.X - 2, there - gap)), sends, T.Send.Color, studio.Sends(p), studio.Settings.Sends.Any(s => s.On && s.Targets.Contains(p.Id)), now);
            Draw(to, Cable.Between(new(size.X - 3, there + gap), new(2, here + half)), receives, T.Receive.Color, receives.Count > 0, p.Incoming.Count > 0, now);
        }
    }
    private static void Line(CanvasDrawingSession to, Cable c, Color color, CanvasStrokeStyle style) { using var b = new CanvasPathBuilder(to); b.BeginFigure(c.A); b.AddCubicBezier(c.B, c.C, c.D); b.EndFigure(CanvasFigureLoop.Open); using var g = CanvasGeometry.CreatePath(b); to.DrawGeometry(g, color, 1.4f, style); }
    private void Draw(CanvasDrawingSession to, Cable c, List<string> tracks, Color tint, bool live, bool known, double now) {
        var color = live ? tint : known ? Faint(tint, 0.4) : T.HairlineStrong.Color; float way = c.D.X > c.A.X ? 1 : -1, head = compact ? 5 : 6.5f;
        to.FillCircle(c.A, 2.4f, color); to.DrawLine(c.D.X - way * head, c.D.Y - head * 0.72f, c.D.X, c.D.Y, color, compact ? 1.5f : 1.8f, round); to.DrawLine(c.D.X - way * head, c.D.Y + head * 0.72f, c.D.X, c.D.Y, color, compact ? 1.5f : 1.8f, round);
        if (!live || (!T.Moves && studio.Waves.Demo == null)) { Line(to, c, color, round); return; }
        // Three strings share one loudness; each swings with its own wavelength. All of them move towards the arrow.
        var steps = Math.Max(24, (int)(c.Length / 2)); var height = compact ? 5.5f : Row > 80 ? 14 : 9; Span<float> loud = stackalloc float[steps + 1];
        for (var i = 0; i <= steps; i++) { var t = i / (float)steps; var end = Math.Min(1, Math.Min(t / 0.16f, (1 - t) / 0.16f)); foreach (var id in tracks) loud[i] = Math.Max(loud[i], (float)studio.Waves.Value(id, now - t * 0.75)); loud[i] *= end * end * (3 - 2 * end) * height; }
        foreach (var s in strings) {
            using var b = new CanvasPathBuilder(to); var turn = (float)(now * s.Speed % 1);
            for (var i = 0; i <= steps; i++) { var t = i / (float)steps; var (point, normal) = c.At(t); var q = point + normal * (loud[i] * s.Size * MathF.Sin(2 * MathF.PI * (t * c.Length / s.Wave - turn))); if (i == 0) b.BeginFigure(q); else b.AddLine(q); }
            b.EndFigure(CanvasFigureLoop.Open); using var g = CanvasGeometry.CreatePath(b); to.DrawGeometry(g, Faint(tint, s.Alpha), s.Width, round);
        }
    }
}

/// A breath of colour from both sides, grey in the middle. A gradient this faint has only about 25 steps, which a good screen shows as stripes.
/// So every pixel is rounded with its own noise, and the veil is equally strong everywhere: Windows rounds once more when it lays it over the window, and that way it rounds the same everywhere.
public sealed partial class Haze : Grid {
    private const int Veil = 26; private readonly ImageBrush brush = new() { Stretch = Stretch.Fill }; private Color left, right; private double grey; private XamlRoot? root; private (int, int, Color, Color, double) drawn;
    public Haze() {
        CornerRadius = new(8); IsHitTestVisible = false; Background = brush; SizeChanged += (_, _) => Draw();
        Loaded += (_, _) => { root = XamlRoot; root.Changed += Rescaled; Draw(); }; Unloaded += (_, _) => { if (root != null) root.Changed -= Rescaled; root = null; };
    }
    private void Rescaled(XamlRoot r, XamlRootChangedEventArgs e) => Draw();
    public void Set(Color from, Color to, bool dark) { left = from; right = to; grey = dark ? 40 : 251; Draw(); } // the card's own grey
    private void Draw() {
        var scale = XamlRoot?.RasterizationScale ?? 1; int w = (int)Math.Round(ActualWidth * scale), h = (int)Math.Round(ActualHeight * scale); if (w < 2 || h < 2 || drawn == (w, h, left, right, grey)) return; drawn = (w, h, left, right, grey);
        const double Round = 0.25; var full = Math.Sqrt(1 + Round * Round) - Round; // the curve's bend in the middle, so that no edge shows there
        var line = new float[w * 3]; for (var x = 0; x < w; x++) {
            var at = 2.0 * x / (w - 1) - 1; var c = at < 0 ? left : right; var much = (Math.Sqrt(at * at + Round * Round) - Round) / full; float Mix(byte v) => (float)((grey + (v - grey) * much) * Veil / 255 + 0.5);
            line[x * 3] = Mix(c.B); line[x * 3 + 1] = Mix(c.G); line[x * 3 + 2] = Mix(c.R);
        }
        // The difference of neighbouring random numbers is noise without coarse patches.
        var random = new Random(1); var pixels = new byte[w * h * 4]; Span<float> last = stackalloc float[3]; for (int y = 0, i = 0; y < h; y++) for (var x = 0; x < w; x++) {
            for (var k = 0; k < 3; k++) { var n = random.NextSingle(); pixels[i++] = (byte)Math.Clamp(line[x * 3 + k] + n - last[k], 0, Veil); last[k] = n; } pixels[i++] = Veil;
        }
        var bitmap = new WriteableBitmap(w, h); using (var to = bitmap.PixelBuffer.AsStream()) to.Write(pixels); bitmap.Invalidate(); brush.ImageSource = bitmap;
    }
}
