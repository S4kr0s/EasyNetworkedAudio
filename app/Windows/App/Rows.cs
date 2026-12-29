using System.Diagnostics;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Automation.Peers;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using static EasyNetworkedAudio.Texts;

namespace EasyNetworkedAudio;

public static class Glyph {
    public static readonly string Everything = OperatingSystem.IsWindowsVersionAtLeast(10, 0, 22000) ? "\uE7C4" : "\uE737";
    public const string Pause = "\uE769", Play = "\uE768", Speaker = "\uE767", Mic = "\uE720", Note = "\uEC4F", Branch = "\uE8AB", Warning = "\uE7BA", More = "\uE712", Plus = "\uE710", Muted = "\uE74F", Low = "\uE993", Chevron = "\uE70D", Check = "\uE73E";
    private static bool Virtual(string name) => name.Contains("CABLE", StringComparison.Ordinal) || name.Contains("virtual", StringComparison.OrdinalIgnoreCase) || name.Contains("Voicemeeter", StringComparison.OrdinalIgnoreCase);
    public static string Source(string kind, string name = "") => kind switch { "system" => Everything, "app" => Note, _ => Virtual(name) ? Branch : Mic };
    public static string Output(string kind, string name = "") => kind == "mic" ? Mic : Virtual(name) ? Branch : Speaker;
}

/// A quiet button that shows a value and opens a menu to change it.
public sealed partial class Choice : ContentControl {
    private readonly TextBlock text; private readonly FontIcon icon; private readonly Button button; private readonly string about;
    public Choice(string about, double size, Action<MenuFlyout> fill, bool strong = false, bool quiet = false) {
        this.about = about; text = Ui.Text("", size, quiet ? T.Secondary : T.Ink, strong); icon = Ui.Symbol("", 13, T.Secondary); IsTabStop = false; VerticalAlignment = VerticalAlignment.Center; HorizontalAlignment = HorizontalAlignment.Left; HorizontalContentAlignment = HorizontalAlignment.Stretch;
        var arrow = Ui.Symbol(Glyph.Chevron, 9, T.Secondary); arrow.Margin = new(7, 2, 0, 0); icon.Margin = new(0, 0, 7, 0); var row = Ui.Row(0, null, icon, text, arrow); row.ColumnDefinitions[1].Width = new(1, GridUnitType.Star); icon.Show(false);
        Content = button = Ui.Quiet(row, () => { var m = new MenuFlyout { ShouldConstrainToRootBounds = false, Placement = Microsoft.UI.Xaml.Controls.Primitives.FlyoutPlacementMode.BottomEdgeAlignedLeft }; fill(m); m.ShowAt(this); }); button.HorizontalAlignment = HorizontalAlignment.Stretch;
    }
    public void Show(string value, string glyph = "") { text.Say(value); icon.Glyph = glyph; icon.Show(glyph != ""); button.Named($"{about}: {value}", false); ToolTipService.SetToolTip(button, text.IsTextTrimmed ? value : null); }

    public static void Title(MenuFlyout m, string text) { if (m.Items.Count > 0) m.Items.Add(new MenuFlyoutSeparator()); m.Items.Add(new MenuFlyoutItem { Text = text, IsEnabled = false, FontSize = Ui.Label }); }
    public static void Item(MenuFlyout m, string text, bool on, Action choose, string glyph = "") { var i = new RadioMenuFlyoutItem { Text = text, IsChecked = on, GroupName = Guid.NewGuid().ToString() }; if (glyph != "") i.Icon = new FontIcon { Glyph = glyph }; i.Click += (_, _) => choose(); m.Items.Add(i); }
    public static void Sources(MenuFlyout m, Studio studio, string? current, Action<string> choose) {
        void Add(Port p) => Item(m, p.Kind == "system" ? Tr("System audio") : p.Name, p.Id == current, () => choose(p.Id), Glyph.Source(p.Kind, p.Name)); var all = studio.Catalog.Inputs;
        foreach (var p in all.Where(p => p.Kind == "system")) Add(p);
        if (all.Any(p => p.Kind == "app")) { Title(m, Tr("Apps with sound")); foreach (var p in all.Where(p => p.Kind == "app")) Add(p); }
        if (all.Any(p => !p.IsTap)) { Title(m, Tr("Inputs")); foreach (var p in all.Where(p => !p.IsTap)) Add(p); }
    }
    public static string OutputName(string kind, string name) => kind == "default" ? Tr("Default output (%@)", name) : name;
}

/// The program's own icon when the source is an app, otherwise a symbol on a soft square.
public sealed partial class SourceIcon : Plate {
    private static readonly Dictionary<string, string> places = []; private string shown = ""; private readonly double size; private readonly Brush ink, tint;
    public SourceIcon(double size, Brush ink, Brush tint) { this.size = size; this.ink = ink; this.tint = tint; Width = Height = size; CornerRadius = new(6); VerticalAlignment = VerticalAlignment.Center; AutomationProperties.SetAccessibilityView(this, AccessibilityView.Raw); }
    public async void Show(string id, string glyph) {
        if (shown == id + glyph) return; shown = id + glyph; Background = tint; Child = new Viewbox { Width = size * 0.5, Height = size * 0.5, Child = Ui.Symbol(glyph, 16, ink) };
        if (!id.StartsWith("app:") || Place(id[4..]) is not { } path) return;
        try {
            var file = await Windows.Storage.StorageFile.GetFileFromPathAsync(path); using var thumb = await file.GetThumbnailAsync(Windows.Storage.FileProperties.ThumbnailMode.SingleItem, 64); var image = new BitmapImage(); await image.SetSourceAsync(thumb);
            if (shown == id + glyph) { Background = null; Child = new Image { Source = image, Width = size, Height = size }; }
        } catch (Exception) { } // the symbol stays
    }
    private static string? Place(string exe) {
        if (places.TryGetValue(exe, out var known)) return known;
        foreach (var p in Process.GetProcessesByName(System.IO.Path.GetFileNameWithoutExtension(exe))) using (p) try { if (p.MainModule?.FileName is { } path) return places[exe] = path; } catch (Exception) { } // a program of another user or an administrator
        return null;
    }
}

/// How loud a stream is right now: green, orange from -6 dB, red from -1 dB, as in EasyKit.
public sealed partial class Meter : Grid {
    private readonly Border fill = new() { CornerRadius = new(2), HorizontalAlignment = HorizontalAlignment.Left }; private readonly LinearGradientBrush ink = new() { MappingMode = BrushMappingMode.Absolute }; private readonly GradientStop[] stops = [.. Enumerable.Range(0, 6).Select(_ => new GradientStop())]; private double value;
    public Meter(double height) {
        Height = height; VerticalAlignment = VerticalAlignment.Center; Children.Add(new Border { Background = T.Groove, CornerRadius = new(2) }); Children.Add(fill); fill.Background = ink; foreach (var s in stops) ink.GradientStops.Add(s);
        SizeChanged += (_, _) => Draw(); this.WhileLoaded(() => { T.Changed += Draw; Draw(); }, () => T.Changed -= Draw); AutomationProperties.SetAccessibilityView(this, AccessibilityView.Raw);
    }
    public double Decibels { set { var v = Math.Clamp((value + 60) / 60, 0, 1); if (Math.Abs(v - this.value) < 0.001) return; this.value = v; fill.Width = ActualWidth * v; } }
    private void Draw() {
        ink.StartPoint = new(0, 0); ink.EndPoint = new(Math.Max(1, ActualWidth), 0); var at = new[] { 0, 0.9, 0.9, 59 / 60.0, 59 / 60.0, 1 }; var of = new[] { T.Live, T.Live, T.Warn, T.Warn, T.Danger, T.Danger };
        for (var i = 0; i < 6; i++) { stops[i].Offset = at[i]; stops[i].Color = of[i].Color; } fill.Width = ActualWidth * value;
    }
}

public sealed partial class Problem : Grid {
    private readonly TextBlock text = Ui.Text("", Ui.Label, T.Warn, false, true);
    public Problem() { ColumnSpacing = 7; var icon = Ui.Symbol(Glyph.Warning, 13, T.Warn); icon.VerticalAlignment = VerticalAlignment.Top; icon.Margin = new(0, 2, 0, 0); ColumnDefinitions.Add(new() { Width = GridLength.Auto }); ColumnDefinitions.Add(new() { Width = new(1, GridUnitType.Star) }); SetColumn(text, 1); Children.Add(icon); Children.Add(text); AutomationProperties.SetLiveSetting(text, AutomationLiveSetting.Polite); }
    public void Show(string? what) { Ui.Show(this, what != null); if (what != null) text.Say(what); }
}

/// One source on this computer: what it is, where it goes, and whether it is on.
public sealed class SendRow {
    public readonly StackPanel View;
    private readonly Studio studio; private readonly int id; private readonly bool compact; private readonly SourceIcon icon; private readonly Choice source; private readonly Button options; private readonly ToggleSwitch on; private readonly Rows<PeerStatus> targets; private readonly Problem problem = new(); private readonly TextBlock slower = Ui.Text("", Ui.Label, T.Secondary, false, true); private readonly Meter meter = new(3);
    private SendRoute Route => studio.Settings.Sends.Find(r => r.Id == id) ?? new() { Id = id };

    public SendRow(Studio studio, int id, bool compact) {
        this.studio = studio; this.id = id; this.compact = compact; var size = compact ? 24.0 : 30; icon = new(size, T.Send, T.SendTint);
        source = new(Tr("Send"), Ui.Body, m => Choice.Sources(m, studio, Route.Source, s => studio.Choose(s, id)), true);
        options = Ui.Tool(Glyph.More, Tr("Options"), Options); options.Width = 30; on = Ui.Switch(T.Send, v => studio.Edit(id, r => r.On = v)); options.Show(!compact);
        var list = new StackPanel { Spacing = 2 }; targets = new(list, p => p.Id, Target); var below = Ui.Column(8, list, meter, slower, problem); below.Margin = new(size + 10, 0, 0, 0);
        View = Ui.Column(compact ? 6 : 8, Ui.Row(10, source, icon, source, options, on), below); View.WhileLoaded(() => studio.Waves.Changed += Levels, () => studio.Waves.Changed -= Levels);
    }
    private void Levels() => meter.Decibels = studio.Waves.Decibels($"send {id}");
    public void Update() {
        var r = Route; var port = studio.Port(r.Source); var name = port is null ? r.Source.StartsWith("app:") ? System.IO.Path.GetFileNameWithoutExtension(r.Source[4..]) : Tr("Missing source") : port.Kind == "system" ? Tr("System audio") : port.Name;
        icon.Show(r.Source, port is null ? r.Source.StartsWith("app:") ? Glyph.Note : "\uE897" : Glyph.Source(port.Kind, port.Name)); source.Show(name); on.Put(r.On); on.Named(name, false); ToolTipService.SetToolTip(on, r.On ? Tr("Stop sending") : Tr("Start sending"));
        targets.Update(studio.Peers); meter.Show(studio.Running(id)); problem.Show(studio.Problem(r)); slower.Say(studio.Slower(r) ?? ""); slower.Show(slower.Text != ""); if (studio.Waves.Demo != null) Levels();
    }
    private void Options() {
        var m = new MenuFlyout { ShouldConstrainToRootBounds = false }; var r = Route; var channels = studio.Port(r.Source) is { IsTap: false } p ? p.Channels : 0;
        if (channels > 1) foreach (var (title, right) in new[] { (Tr("Left channel"), false), (Tr("Right channel"), true) }) {
            var sub = new MenuFlyoutSubItem { Text = title };
            for (var c = 0; c < channels; c++) { var n = c; var i = new RadioMenuFlyoutItem { Text = Tr("Input %lld", c + 1), GroupName = title, IsChecked = c == (right ? r.Right : r.Left) }; i.Click += (_, _) => studio.Edit(id, x => { if (right) x.Right = n; else x.Left = n; }); sub.Items.Add(i); }
            m.Items.Add(sub);
        }
        var remove = new MenuFlyoutItem { Text = Tr("Remove"), Icon = new FontIcon { Glyph = "\uE74D" } }; remove.Click += (_, _) => studio.Edit(s => s.Sends.RemoveAll(x => x.Id == id)); if (m.Items.Count > 0) m.Items.Add(new MenuFlyoutSeparator()); m.Items.Add(remove); m.ShowAt(options);
    }
    private (FrameworkElement, Action<PeerStatus>) Target(string peer) {
        var name = Ui.Text("", compact ? Ui.Label : 13); var mark = new Grid { Width = 16, Height = 16, VerticalAlignment = VerticalAlignment.Center }; var ring = new Microsoft.UI.Xaml.Shapes.Ellipse { StrokeThickness = 1.4 }; var tick = Ui.Symbol(Glyph.Check, 9, T.OnTint); mark.Children.Add(ring); mark.Children.Add(tick);
        var pick = Ui.Quiet(Ui.Row(8, name, mark, name), () => studio.Edit(id, r => { if (!r.Targets.Remove(peer)) r.Targets.Add(peer); }), "Bare"); pick.HorizontalAlignment = HorizontalAlignment.Left;
        var note = Ui.Text("", Ui.Label, T.Secondary); note.Margin = new(0, 0, -8, 0); var output = new Choice(Tr("Choose output"), Ui.Label, m => {
            var now = studio.Peer(peer); Choice.Title(m, Tr("Play on, at %@", now.Name)); var playing = now.State.Playing.Find(x => x.Stream == id)?.Output;
            foreach (var o in now.State.Outputs) Choice.Item(m, Choice.OutputName(o.Kind, o.Name), o.Id == playing, () => studio.Play(id, o.Id, peer), Glyph.Output(o.Kind, o.Name));
        }, false, true) { HorizontalAlignment = HorizontalAlignment.Right, MaxWidth = compact ? 140 : 176 };
        var row = Ui.Row(8, pick, pick, note, output); row.Height = 30;
        return (row, p => {
            var r = Route; var to = r.Targets.Contains(peer); name.Say(p.Name); name.Foreground = to ? T.Ink : T.Secondary; tick.Show(to); ring.Fill = to ? p.Online ? T.Send : T.Secondary : T.Clear; ring.Stroke = to ? T.Clear : T.Disabled;
            pick.Named(to ? Tr("Stop sending to %@", p.Name) : Tr("Send to %@ too", p.Name)); var there = p.State; var off = there.Muted.Contains(id); var choose = to && p.Online && r.On && there.Outputs.Count > 0 && !off;
            output.Visibility = choose ? Visibility.Visible : Visibility.Collapsed; if (choose) { var o = there.Outputs.Find(x => x.Id == there.Playing.Find(y => y.Stream == id)?.Output); output.Show(o?.Name ?? Tr("Choose output"), Glyph.Output(o?.Kind ?? "", o?.Name ?? "")); }
            note.Say(!to ? "" : !p.Online ? Tr("Not reachable") : r.On && off ? Tr("Off there") : ""); note.Show(note.Text != "");
        });
    }
}

/// A stream from another computer: where it plays here, how loud, and whether it is on.
public sealed class ReceiveRow {
    public readonly StackPanel View;
    private readonly Studio studio; private readonly string peer; private readonly int stream; private readonly SourceIcon icon; private readonly TextBlock title = Ui.Text("", Ui.Body, null, true), from = Ui.Text("", Ui.Label, T.Secondary), delay = Ui.Text("", Ui.Label, T.Secondary), percent = Ui.Text("", Ui.Label, T.Secondary);
    private readonly ToggleSwitch on; private readonly Choice output, pair; private readonly Problem problem = new(); private readonly TextBlock slower = Ui.Text("", Ui.Label, T.Secondary, false, true); private readonly Meter meter = new(4); private readonly FontIcon loud = Ui.Symbol(Glyph.Low, 14, T.Secondary); private readonly StackPanel below; private readonly Slider slider; private bool showing;
    private ReceiveRoute Route => studio.Settings.Receive(peer, stream);

    public ReceiveRow(Studio studio, string id, bool compact) {
        this.studio = studio; peer = id[..id.IndexOf(':')]; stream = int.Parse(id[(id.IndexOf(':') + 1)..]); var size = compact ? 24.0 : 30; icon = new(size, T.Receive, T.ReceiveTint);
        on = Ui.Switch(T.Receive, v => studio.Edit(peer, stream, r => r.On = v)); var names = Ui.Column(0, title, from);
        output = new(Tr("Choose output"), Ui.Label, m => { foreach (var o in studio.Catalog.Outputs) Choice.Item(m, Choice.OutputName(o.Kind, o.Name), o.Id == Route.Output, () => studio.Edit(peer, stream, r => { r.Output = o.Id; r.Pair = 0; }), Glyph.Output(o.Kind, o.Name)); });
        pair = new(Tr("Choose output"), Ui.Label, m => { for (var n = 0; n + 1 < (studio.Output(Route.Output)?.Channels ?? 2); n += 2) { var c = n; Choice.Item(m, Tr("Channels %lld + %lld", n + 1, n + 2), Route.Pair == n, () => studio.Edit(peer, stream, r => r.Pair = c)); } });
        // The level runs inside the volume slider; the mark is 100 %.
        slider = new() { Minimum = 0, Maximum = 200, StepFrequency = 1, SmallChange = 5, LargeChange = 20, IsThumbToolTipEnabled = false, VerticalAlignment = VerticalAlignment.Center, Margin = new(0) }; foreach (var k in new[] { "", "PointerOver", "Pressed", "Disabled" }) { slider.Resources["SliderTrackFill" + k] = T.Clear; slider.Resources["SliderTrackValueFill" + k] = T.Clear; }
        foreach (var k in new[] { "", "PointerOver", "Pressed" }) slider.Resources["SliderThumbBackground" + k] = T.Receive; slider.Named(Tr("Volume"), false);
        slider.ValueChanged += (_, e) => { if (showing) return; var v = Math.Abs(e.NewValue - 100) < 4 ? 100 : Math.Round(e.NewValue); if (v != e.NewValue) { slider.Value = v; return; } studio.Edit(peer, stream, r => r.Volume = v / 100); };
        meter.Margin = new(9, 0, 9, 0); var mark = new Border { Width = 1, Height = 12, Background = T.HairlineStrong, HorizontalAlignment = HorizontalAlignment.Center }; var bar = new Grid { Height = 32, Children = { meter, mark, slider } };
        var back = Ui.Quiet(percent, () => studio.Edit(peer, stream, r => r.Volume = 1), "Bare").Named(Tr("Back to 100 %")); back.MinWidth = 48; back.HorizontalContentAlignment = HorizontalAlignment.Right; back.Margin = new(0, 0, -6, 0); percent.HorizontalAlignment = HorizontalAlignment.Right; loud.Width = 16;
        var where = Ui.Row(6, output, output, pair, delay); below = Ui.Column(compact ? 2 : 4, where, slower, Ui.Row(8, bar, loud, bar, back), problem); below.Margin = new(size + 10, 0, 0, 0);
        View = Ui.Column(compact ? 5 : 7, Ui.Row(10, names, icon, names, on), below); View.WhileLoaded(() => studio.Waves.Changed += Levels, () => studio.Waves.Changed -= Levels);
    }
    private void Levels() => meter.Decibels = studio.Waves.Decibels($"{peer}:{stream}");
    public void Update(ReceiveStatus s) {
        var p = studio.Peer(peer); var r = Route; var source = p.State.Streams.Find(x => x.Id == stream); var port = studio.Output(r.Output); showing = true;
        icon.Show("", Glyph.Source(source?.Kind ?? "system", source?.Name ?? "")); title.Say(source?.Kind == "system" ? Tr("System audio") : source?.Name ?? Tr("Sound")); from.Say(Tr("from %@", p.Name)); on.Put(r.On); on.Named($"{title.Text} {from.Text}", false); ToolTipService.SetToolTip(on, r.On ? Tr("Stop playing this here") : Tr("Play this here"));
        below.Show(r.On); output.Show(port?.Name ?? Tr("Missing output"), Glyph.Output(port?.Kind ?? "", port?.Name ?? "")); pair.Visibility = port?.Channels > 2 ? Visibility.Visible : Visibility.Collapsed; pair.Show($"{r.Pair + 1} + {r.Pair + 2}");
        delay.Say(s.Running ? Tr("%.1f ms", s.Latency) : ""); slower.Say(s.Running ? Studio.Slower(source?.Slow) ?? "" : ""); slower.Show(slower.Text != ""); slider.Value = r.Volume * 100; percent.Say($"{Math.Round(r.Volume * 100)} %"); percent.Foreground = r.Volume > 1 ? T.Warn : T.Secondary; loud.Glyph = r.Volume == 0 ? Glyph.Muted : Glyph.Low; problem.Show(s.Error is { } e ? Reported(e) : null); showing = false; if (studio.Waves.Demo != null) Levels();
    }
}

public sealed partial class ModePicker : Plate {
    private readonly Studio studio; private readonly RadioButton[] parts; private bool showing;
    public static string Title(Mode m) => m switch { Mode.Fastest => Tr("Fastest"), Mode.Balanced => Tr("Balanced"), _ => Tr("Steady") };
    public static string Hint(Mode m) => m switch { Mode.Fastest => Tr("As little delay as the devices and the network allow."), Mode.Balanced => Tr("A little more delay, fewer gaps on a busy computer."), _ => Tr("For Wi-Fi with dropouts or an overloaded computer.") };
    public ModePicker(Studio studio) {
        this.studio = studio; var g = new Grid { ColumnSpacing = 2 }; Child = g; Padding = new(2); CornerRadius = new(6); Background = T.Tile; BorderBrush = T.Hairline; BorderThickness = new(1); VerticalAlignment = VerticalAlignment.Center; var group = Guid.NewGuid().ToString();
        parts = [.. Enum.GetValues<Mode>().Select(m => { var b = new RadioButton { Content = Title(m), GroupName = group, Style = Ui.Styled("Segment"), HorizontalAlignment = HorizontalAlignment.Stretch }.Named(Title(m), false); ToolTipService.SetToolTip(b, Hint(m)); b.Checked += (_, _) => { if (!showing) studio.Edit(s => s.Mode = m); }; g.ColumnDefinitions.Add(new() { Width = new(1, GridUnitType.Star) }); Grid.SetColumn(b, (int)m); g.Children.Add(b); return b; })];
        AutomationProperties.SetName(this, Tr("Delay"));
    }
    public void Update() { showing = true; parts[(int)studio.Settings.Mode].IsChecked = true; showing = false; }
}

/// What the app does right now, in one word.
public sealed partial class StateChip : Plate {
    private readonly TextBlock text = Ui.Text("", Ui.Label, null, true); private readonly Microsoft.UI.Xaml.Shapes.Ellipse dot = new() { Width = 7, Height = 7, VerticalAlignment = VerticalAlignment.Center, Margin = new(0, 1, 7, 0) };
    public StateChip() { Height = 26; CornerRadius = new(13); Padding = new(11, 0, 11, 1); Background = T.Tile; BorderBrush = T.Hairline; BorderThickness = new(1); VerticalAlignment = VerticalAlignment.Center; Child = Ui.Row(0, null, dot, text); AutomationProperties.SetLiveSetting(text, AutomationLiveSetting.Polite); }
    public void Update(Studio s) {
        var (word, ink) = s.Settings.Peers.Count == 0 ? (Tr("Not set up"), T.Secondary) : s.Settings.Paused ? (Tr("Paused"), T.Warn) : s.Live ? (Tr("Live"), T.Live) : s.Peers.Any(p => p.Online) ? (Tr("Connected"), T.Secondary) : (Tr("Waiting"), T.Secondary);
        text.Say(word); text.Foreground = dot.Fill = ink; dot.Show(ink != T.Secondary);
    }
}
