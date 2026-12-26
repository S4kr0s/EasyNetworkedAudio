using System.Runtime.InteropServices;
using Microsoft.UI.Input;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Windows.Graphics;
using static EasyNetworkedAudio.Texts;

namespace EasyNetworkedAudio;

/// A window that is as large as its content, on Mica (Windows 11) or a plain colour (Windows 10). Higher content than the screen scrolls.
public class FittingWindow : Window {
    protected readonly Grid Root = new(); protected readonly FrameworkElement Body; protected readonly double Wide; private readonly ScrollViewer scroll = new() { VerticalScrollBarVisibility = ScrollBarVisibility.Auto }; private readonly double limit; private bool shown; private readonly double bar;
    private readonly Microsoft.UI.System.ThemeSettings contrast;
    public event Action<bool> Seen = _ => { }; private bool seen;
    protected nint Handle => WinRT.Interop.WindowNative.GetWindowHandle(this);
    public readonly OverlappedPresenter Presenter = OverlappedPresenter.Create();
    private double Scale => GetDpiForWindow(Handle) / 96.0;

    public FittingWindow(FrameworkElement body, double width, string title, UIElement? tools = null, double limit = 4000, bool flyout = false, bool dialog = false) {
        Body = body; Wide = width; this.limit = limit; Title = title; AppWindow.SetIcon(Path.Combine(AppContext.BaseDirectory, "app.ico")); contrast = Microsoft.UI.System.ThemeSettings.CreateForWindowId(AppWindow.Id);
        AppWindow.SetPresenter(Presenter); Presenter.IsResizable = Presenter.IsMaximizable = false; Presenter.IsMinimizable = !dialog; SystemBackdrop = flyout ? new DesktopAcrylicBackdrop() : T.Mica ? new MicaBackdrop() : null; if (!flyout && !T.Mica) Root.Background = T.Window;
        scroll.Content = body; Root.RowDefinitions.Add(new() { Height = GridLength.Auto }); Root.RowDefinitions.Add(new()); Root.Children.Add(scroll); Grid.SetRow(scroll, 1); body.VerticalAlignment = VerticalAlignment.Top;
        if (flyout) { Presenter.SetBorderAndTitleBar(true, false); Presenter.IsAlwaysOnTop = true; AppWindow.IsShownInSwitchers = false; }
        else {
            bar = 48; ExtendsContentIntoTitleBar = true; AppWindow.TitleBar.PreferredHeightOption = TitleBarHeightOption.Tall;
            var top = new TitleBar { Title = dialog ? "" : title, IconSource = dialog ? null : new ImageIconSource { ImageSource = new Microsoft.UI.Xaml.Media.Imaging.BitmapImage(new Uri(Path.Combine(AppContext.BaseDirectory, "app.ico"))) }, RightHeader = tools, Height = bar }; Root.Children.Add(top); SetTitleBar(top);
        }
        Content = Root; void Look() { T.Use(Root.ActualTheme); if (!flyout) { AppWindow.TitleBar.ButtonForegroundColor = T.Ink.Color; if (T.Contrast) Root.Background = T.Window; else if (T.Mica) Root.Background = null; } }
        Root.ActualThemeChanged += (_, _) => Look(); contrast.Changed += (_, _) => Look(); Look(); body.SizeChanged += (_, _) => Fit(); Root.Loaded += (_, _) => { Root.XamlRoot.Changed += (_, _) => Fit(); Fit(); };
        VisibilityChanged += (_, _) => Look2(); AppWindow.Changed += (_, e) => { Look2(); if (e.DidSizeChange && shown) Placed(Area, false); }; Closed += (_, _) => { if (seen) { seen = false; Seen(false); } };
    }
    private void Look2() { var now = AppWindow.IsVisible && Presenter.State != OverlappedPresenterState.Minimized; if (now != seen) { seen = now; Seen(now); } }

    private RectInt32 Area => DisplayArea.GetFromWindowId(AppWindow.Id, DisplayAreaFallback.Nearest).WorkArea;
    private void Fit() {
        if (Body.ActualHeight < 1) return; var area = Area; var size = new SizeInt32((int)Math.Ceiling(Wide * Scale), (int)Math.Min(Math.Ceiling((Math.Min(Body.ActualHeight, limit) + bar) * Scale), area.Height - 24 * Scale));
        GetClientRect(Handle, out var inner); var edge = new SizeInt32(AppWindow.Size.Width - inner.Width, AppWindow.Size.Height - inner.Height); // ResizeClient would add a title bar that is not there
        if (inner.Width != size.Width || inner.Height != size.Height) AppWindow.Resize(new(size.Width + edge.Width, size.Height + edge.Height)); Placed(area, !shown); if (!shown) { shown = true; Cloak(false); }
    }
    /// The first time in the middle of the screen or of the window it belongs to; later only so that it does not hang out below or on the right.
    protected virtual void Placed(RectInt32 area, bool first) {
        var s = AppWindow.Size; var p = AppWindow.Position; if (first) { var o = Owner is { AppWindow.IsVisible: true } w ? new RectInt32(w.AppWindow.Position.X, w.AppWindow.Position.Y, w.AppWindow.Size.Width, w.AppWindow.Size.Height) : area; p = new(o.X + (o.Width - s.Width) / 2, Owner == null ? o.Y + (o.Height - s.Height) * 2 / 5 : o.Y + Math.Max(40, (o.Height - s.Height) / 2)); }
        PointInt32 to = new(Math.Min(p.X, area.X + Math.Max(0, area.Width - s.Width)), Math.Max(area.Y, Math.Min(p.Y, area.Y + area.Height - s.Height))); if (first || to != p) AppWindow.Move(to);
    }
    public Window? Owner { get; init; }
    /// Starts with the focus on nothing visible, so that no button has a frame before someone uses the keyboard.
    public bool Calm { init { calm = scroll.IsTabStop = value; scroll.UseSystemFocusVisuals = false; scroll.Loaded += (_, _) => scroll.Focus(FocusState.Programmatic); } }
    private readonly bool calm;
    public void Present() {
        if (!shown) Cloak(true); // not seen before it has its size
        if (Presenter.State == OverlappedPresenterState.Minimized) Presenter.Restore(); Fit(); Activate(); SetForegroundWindow(Handle); if (calm) scroll.Focus(FocusState.Programmatic);
    }
    private unsafe void Cloak(bool on) { var v = on ? 1 : 0; DwmSetWindowAttribute(Handle, 13, &v, 4); }
    [DllImport("user32")] protected static extern uint GetDpiForWindow(nint window);
    [DllImport("user32")] private static extern int GetClientRect(nint window, out RectInt32 to); [DllImport("user32")] private static extern int SetForegroundWindow(nint window);
    [DllImport("dwmapi")] protected static extern unsafe int DwmSetWindowAttribute(nint window, int what, int* value, int size);
}

/// What the main window shows, without the window around it.
public sealed class Dashboard {
    public readonly StackPanel View, Tools; private readonly Studio studio; private readonly Stage stage; private readonly StateChip chip = new(); private readonly Button pause, source; private readonly Grid cards = new() { ColumnSpacing = 12 }; private readonly Rows<SendRoute> sends; private readonly Rows<ReceiveStatus> receives;
    private readonly TextBlock sendHint = Hint(), receiveHint = Hint(), modeHint = Ui.Text("", Ui.Label, T.Secondary), gaps = Ui.Text("", Ui.Label, T.Secondary); private readonly ModePicker mode; private readonly Grid footer; private readonly Problem problem = new(); private readonly Border shield, update; private readonly TextBlock updateText = Ui.Text("", 13, null, false, true); private readonly Dictionary<string, SendRow> sendRows = []; private readonly Dictionary<string, ReceiveRow> receiveRows = [];
    private static TextBlock Hint() { var t = Ui.Text("", 13, T.Secondary, false, true); t.MinHeight = 64; t.VerticalAlignment = VerticalAlignment.Top; return t; }

    public Dashboard(Studio studio, Action add, Action settings) {
        this.studio = studio; stage = new(studio, false, add); mode = new(studio) { Width = 264 };
        pause = Ui.Tool(Glyph.Pause, Tr("Pause all sound"), () => studio.Edit(s => s.Paused = !s.Paused)); var tools = Ui.Row(2, null, chip, pause, Ui.Tool(Glyph.Plus, Tr("Add a computer"), add), Ui.Tool("\uE713", Tr("Settings"), settings)); chip.Margin = new(0, 0, 8, 0); Tools = Ui.Column(0, tools); Tools.VerticalAlignment = VerticalAlignment.Center; Tools.Margin = new(0, 0, 6, 0);
        var picture = Ui.Box(stage, 20); picture.Padding = new(20, 18, 14, 18); var light = new LinearGradientBrush { StartPoint = new(0, 0), EndPoint = new(1, 0) }; foreach (var _ in Enumerable.Range(0, 4)) light.GradientStops.Add(new()); var glow = new Border { Background = light, CornerRadius = new(8), IsHitTestVisible = false, Opacity = 0.1 };
        void Glow() { Windows.UI.Color C(SolidColorBrush b, byte a) => Windows.UI.Color.FromArgb(a, b.Color.R, b.Color.G, b.Color.B); foreach (var (i, c, at) in new[] { (0, C(T.Send, 255), 0.0), (1, C(T.Send, 0), 0.48), (2, C(T.Receive, 0), 0.52), (3, C(T.Receive, 255), 1.0) }) { light.GradientStops[i].Color = c; light.GradientStops[i].Offset = at; } glow.Show(!T.Contrast); } T.Changed += Glow; Glow();

        source = Ui.Quiet(Ui.Row(6, null, Ui.Symbol(Glyph.Plus, 11, T.Accent), Ui.Text(Tr("Add source"), Ui.Label, T.Accent, true)), () => { var m = new MenuFlyout { ShouldConstrainToRootBounds = false }; Choice.Sources(m, studio, null, studio.AddSource); m.ShowAt(source); }, "Bare").Named(Tr("Add source"), false);
        var sending = new StackPanel { Spacing = 14 }; sends = new(sending, r => r.Id.ToString(), k => { var row = sendRows[k] = new(studio, int.Parse(k), false); return (row.View, _ => row.Update()); }, true); var receiving = new StackPanel { Spacing = 14 }; receives = new(receiving, r => r.Id, k => { var row = receiveRows[k] = new(studio, k, false); return (row.View, row.Update); }, true);
        var left = Card("M9,23 L23,9 M12,9 H23 V20", T.Send, Tr("Send"), source, sendHint, sending); var right = Card("M23,9 L9,23 M20,23 H9 V12", T.Receive, Tr("Receive"), null, receiveHint, receiving); cards.ColumnDefinitions.Add(new()); cards.ColumnDefinitions.Add(new()); Grid.SetColumn(right, 1); cards.Children.Add(left); cards.Children.Add(right);
        footer = Ui.Row(12, modeHint, Ui.Text(Tr("Delay"), Ui.Label, T.Secondary), mode, modeHint, gaps); ToolTipService.SetToolTip(gaps, Tr("Short dropouts since the sound started. If they add up, choose Balanced or Steady."));
        shield = Bar("\uE83D", T.Warn, Ui.Text(Tr("The Windows firewall may keep other computers from finding this one. Windows asks you once for permission."), 13, null, false, true), Tr("Allow…"), async () => { await Firewall.Allow(); Update(); });
        update = Bar("\uE896", T.Accent, updateText, Tr("Install…"), Updater.Install);
        View = Ui.Column(12, new Grid { Children = { picture, glow } }, update, shield, cards, footer, problem); View.Padding = new(20, 4, 20, 18);
    }
    private static Border Bar(string glyph, Brush ink, TextBlock text, string answer, Action run) { var b = Ui.Box(Ui.Row(12, text, Ui.Symbol(glyph, 16, ink), text, Ui.Push(answer, run))); b.Padding = new(16, 10, 10, 10); return b; }
    private static Border Card(string arrow, Brush ink, string title, UIElement? extra, TextBlock hint, StackPanel rows) {
        var name = Ui.Text(title, Ui.Body, null, true); AutomationProperties.SetHeadingLevel(name, Microsoft.UI.Xaml.Automation.Peers.AutomationHeadingLevel.Level2); var head = extra == null ? Ui.Row(8, name, Ui.Drawing(arrow, 18, ink, 2.6), name) : Ui.Row(8, name, Ui.Drawing(arrow, 18, ink, 2.6), name, extra); head.MinHeight = 28; return Ui.Box(Ui.Column(12, head, hint, rows));
    }
    public bool Visible { set => stage.Visible = value; } public Stage Stage => stage;
    public void Update() {
        var s = studio.Settings; var some = s.Peers.Count > 0; chip.Update(studio); stage.Update(); cards.Show(some); footer.Show(some); pause.IsEnabled = some; ((FontIcon)pause.Content).Glyph = s.Paused ? Glyph.Play : Glyph.Pause; pause.Named(s.Paused ? Tr("Resume all sound") : Tr("Pause all sound")); source.IsEnabled = s.FreeStream != null;
        sends.Update(s.Sends); sendHint.Show(s.Sends.Count == 0); sendHint.Say(Tr("Choose what the other computers should hear: everything, one app or an input."));
        var list = studio.Status.Receives; receives.Update(list); receiveHint.Show(list.Count == 0); receiveHint.Say(studio.Peers.Any(p => p.Online) ? Tr("Nothing arrives right now. Start sending on another computer and it appears here.") : Tr("None of your computers is reachable. Open EasyNetworkedAudio there."));
        mode.Update(); modeHint.Say(ModePicker.Hint(s.Mode)); var n = list.Sum(r => r.Gaps); gaps.Say(n == 1 ? Tr("1 gap") : Tr("%d gaps", n)); gaps.Show(n > 0); problem.Show(studio.Status.NetworkError is { } e ? Reported(e) : null); shield.Show(studio.Waves.Demo == null && !(some && studio.Peers.All(p => p.Online)) && Firewall.Closed); update.Show(Updater.Found != null); updateText.Say(Updater.Text ?? "");
    }
}

/// Find a computer, compare six digits on both screens, done.
public sealed class AddComputer {
    public readonly StackPanel View = new() { Spacing = 18, Padding = new(24, 4, 24, 24) }; private readonly Studio studio; private readonly Action close; private Pairing? shown; private StackPanel? list; private string listed = "\n";
    public AddComputer(Studio studio, Action close) { this.studio = studio; this.close = close; }
    /// Before the very first start, because Windows' own question about the firewall explains nothing and covers our window.
    public static StackPanel Question(Action next) {
        var p = Message("\uE83D", T.Accent, Tr("Windows is about to ask you something"), Tr("It wants to know whether other computers may reach EasyNetworkedAudio. Choose “Allow” so they can find it."));
        var go = Ui.Push(Tr("Continue"), next, true); go.MinWidth = 96; go.HorizontalAlignment = HorizontalAlignment.Right; go.Loaded += (_, _) => go.Focus(FocusState.Programmatic); var all = Ui.Column(18, p, go); all.Padding = new(24, 4, 24, 24); return all;
    }
    public void Update() {
        var p = studio.Pairing; if (p != shown) { shown = p; list = null; listed = "\n"; View.Children.Clear(); foreach (var e in Parts(p)) View.Children.Add(e); }
        if (list == null) return; var found = studio.Nearby.Where(n => n.Name != "" && !n.Paired).ToList(); var now = string.Join('\n', found); if (now == listed) return; listed = now; list.Children.Clear();
        if (found.Count == 0) { var wait = Busy(Tr("Looking for computers…")); wait.HorizontalAlignment = HorizontalAlignment.Center; wait.Height = 68; list.Children.Add(wait); }
        foreach (var n in found) { if (list.Children.Count > 0) list.Children.Add(Ui.Line()); var words = Ui.Column(0, Ui.Text(n.Name, Ui.Body, null, true), Ui.Text(n.Address, Ui.Label, T.Secondary)); words.VerticalAlignment = VerticalAlignment.Center; var row = Ui.Row(14, words, Ui.Drawing(Stage.Drawing("desktop"), 24, T.Secondary), words, Ui.Push(Tr("Connect"), () => studio.Pair(n.Address)).Named($"{Tr("Connect")}: {n.Name}", false)); row.Height = 60; row.Padding = new(14, 0, 14, 0); list.Children.Add(row); }
    }
    private IEnumerable<UIElement> Parts(Pairing p) {
        switch (p.Phase) {
        case PairPhase.Compare: case PairPhase.Waiting:
            yield return Head(Tr("Connect to %@?", p.Name), Tr("Only continue if both screens show the same number."));
            var code = Ui.Text(p.Code[..3] + "\u2002" + p.Code[3..], 44, null, true).Named(string.Join(' ', p.Code.ToCharArray()), false); code.CharacterSpacing = 90; code.HorizontalAlignment = HorizontalAlignment.Center; code.FontFamily = new("Segoe UI Variable Display, Segoe UI"); Microsoft.UI.Xaml.Documents.Typography.SetNumeralAlignment(code, FontNumeralAlignment.Tabular); var box = Ui.Box(code, 0); box.Height = 104; yield return box;
            if (p.Phase == PairPhase.Waiting) { yield return Busy(Tr("Now confirm on %@.", p.Name)); yield return Buttons(true); } else yield return Buttons(true, Ui.Push(Tr("The numbers match"), studio.AcceptPairing, true), !p.Incoming);
            break;
        case PairPhase.Calling: var calling = Busy(Tr("Calling the other computer…")); calling.Height = 110; yield return calling; yield return Buttons(true); break;
        case PairPhase.Failed: yield return Message(Glyph.Warning, T.Warn, Tr("That did not work"), Tr("The other computer refused, or it did not answer. Open EasyNetworkedAudio there and try again.")); yield return Buttons(true, Ui.Push(Tr("Try again"), studio.CancelPairing, true)); break;
        case PairPhase.Done: yield return Message("\uEC61", T.Live, Tr("%@ is connected", p.Name), Tr("Both computers remember each other. The sound between them is encrypted.")); yield return Buttons(false, Ui.Push(Tr("Done"), Close, true)); break;
        default:
            yield return Head(Tr("Add a computer"), Tr("Open EasyNetworkedAudio on the other Mac or Windows PC. Both must be in the same network.")); list = new(); yield return Ui.Box(list, 0);
            var address = new TextBox { PlaceholderText = Tr("Not in the list? Enter its address") }.Named(Tr("Not in the list? Enter its address"), false); void Call() { var a = address.Text.Trim(); if (a != "") studio.Pair(a); } var go = Ui.Push(Tr("Connect"), Call); go.IsEnabled = false; address.TextChanged += (_, _) => go.IsEnabled = address.Text.Trim() != ""; address.KeyDown += (_, e) => { if (e.Key == Windows.System.VirtualKey.Enter) Call(); };
            yield return Ui.Row(8, address, address, go); yield return Buttons(true); break;
        }
    }
    private void Close() { studio.CancelPairing(); close(); }
    private static StackPanel Head(string title, string text) => Ui.Column(4, Ui.Text(title, Ui.Hero, null, true, true), Ui.Text(text, Ui.Body, T.Secondary, false, true));
    private static StackPanel Busy(string text) { var p = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 10 }; p.Children.Add(new ProgressRing { Width = 18, Height = 18, MinWidth = 0, MinHeight = 0, VerticalAlignment = VerticalAlignment.Center }); var t = Ui.Text(text, Ui.Body, T.Secondary); AutomationProperties.SetLiveSetting(t, Microsoft.UI.Xaml.Automation.Peers.AutomationLiveSetting.Polite); p.Children.Add(t); return p; }
    private static StackPanel Message(string glyph, Brush ink, string title, string text) { var icon = Ui.Symbol(glyph, 36, ink); var p = Ui.Column(8, icon, Ui.Text(title, Ui.Hero, null, true, true), Ui.Text(text, Ui.Body, T.Secondary, false, true)); p.Margin = new(0, 8, 0, 8); foreach (var t in p.Children.OfType<TextBlock>()) { t.TextAlignment = TextAlignment.Center; t.HorizontalAlignment = HorizontalAlignment.Center; } return p; }
    /// Windows' order: the answer first, then the way out. When another computer asks (`ready` false), a key pressed by chance must not say yes.
    private StackPanel Buttons(bool cancel, Button? main = null, bool ready = true) {
        var p = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, HorizontalAlignment = HorizontalAlignment.Right }; if (main != null) { main.MinWidth = 96; if (ready) main.Loaded += (_, _) => main.Focus(FocusState.Programmatic); p.Children.Add(main); }
        if (cancel) { var c = Ui.Push(Tr("Cancel"), Close); c.MinWidth = 96; if (!ready) c.Loaded += (_, _) => c.Focus(FocusState.Programmatic); c.KeyboardAccelerators.Add(new() { Key = Windows.System.VirtualKey.Escape }); c.KeyboardAcceleratorPlacementMode = Microsoft.UI.Xaml.Input.KeyboardAcceleratorPlacementMode.Hidden; p.Children.Add(c); } return p;
    }
}
