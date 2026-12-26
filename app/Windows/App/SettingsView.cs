using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Automation.Peers;
using Microsoft.UI.Xaml.Controls;
using Microsoft.Win32;
using static EasyNetworkedAudio.Texts;

namespace EasyNetworkedAudio;

/// The same sections as on the Mac, without the virtual microphone: that needs a driver Windows would have to trust.
public sealed class SettingsView {
    public readonly StackPanel View; private readonly Studio studio; private readonly Rows<PeerStatus> peers; private readonly ToggleSwitch visible, start, resume, updates; private readonly RadioButton[] modes; private readonly TextBlock news = Ui.Text("", Ui.Label, T.Secondary, false, true); private readonly Button check; private bool showing;

    public SettingsView(Studio studio, Action add) {
        this.studio = studio; var list = new StackPanel(); peers = new(list, p => p.Id, Computer, true); visible = Ui.Switch(null, v => studio.Edit(s => s.Visible = v)); start = Ui.Switch(null, Autostart.Set); resume = Ui.Switch(null, v => studio.Edit(s => s.Resume = v)); updates = Ui.Switch(null, v => Updater.Automatic = v);
        var plus = Ui.Push("", add); plus.Content = Ui.Row(8, null, Ui.Symbol(Glyph.Plus, 12), Ui.Text(Tr("Add a computer…"))); plus.Named(Tr("Add a computer…"), false); var adding = new Border { Child = plus, Padding = new(16, 12, 16, 12) }; plus.HorizontalAlignment = HorizontalAlignment.Left; var group = Guid.NewGuid().ToString();
        modes = [.. Enum.GetValues<Mode>().Select(m => { var b = new RadioButton { Content = Words(ModePicker.Title(m), ModePicker.Hint(m)), GroupName = group, Padding = new(10, 0, 0, 0), Margin = new(14, 10, 14, 10), VerticalContentAlignment = VerticalAlignment.Center, HorizontalAlignment = HorizontalAlignment.Stretch }.Named(ModePicker.Title(m), false); AutomationProperties.SetHelpText(b, ModePicker.Hint(m)); b.Checked += (_, _) => { if (!showing) studio.Edit(s => s.Mode = m); }; return b; })];
        check = Ui.Push(Tr("Check for Updates…"), async () => { if (Updater.Found != null) Updater.Install(); else await Updater.Check(true); }); var version = Ui.Column(1, Ui.Text(Tr("Version %@", Program.Version)), news); version.VerticalAlignment = VerticalAlignment.Center;
        var source = new HyperlinkButton { Content = Tr("Source Code on GitHub"), NavigateUri = new(Updater.Home), Padding = new(6, 4, 6, 4) }; var copy = new HyperlinkButton { Content = Tr("Copy Diagnostics"), Padding = new(6, 4, 6, 4) }; ToolTipService.SetToolTip(copy, Tr("Copies system and app details for a bug report. Nothing is sent.")); copy.Click += (_, _) => { var d = new Windows.ApplicationModel.DataTransfer.DataPackage(); d.SetText(Diagnostics()); Windows.ApplicationModel.DataTransfer.Clipboard.SetContent(d); copy.Content = Tr("Copied"); };
        var links = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, Margin = new(-6, 2, 0, 0) }; links.Children.Add(source); links.Children.Add(copy);
        View = Ui.Column(6,
            Title(Tr("Computers")), Card(list, adding, Row(Tr("Let new computers find this one"), Tr("Turn this off once all your computers are connected. They keep working."), visible)),
            Title(Tr("Delay")), Card(modes),
            Title(Tr("General")), Card(Row(Tr("Start with Windows"), null, start), Row(Tr("Continue where it stopped when the app opens"), null, resume), Row(Tr("Automatically check for updates"), null, updates), Row(version, check)), links);
        View.Padding = new(20, 0, 20, 20);
    }
    private static TextBlock Title(string text) { var t = Ui.Text(text, Ui.Body, null, true); t.Margin = new(2, 12, 0, 2); AutomationProperties.SetHeadingLevel(t, AutomationHeadingLevel.Level2); return t; }
    private static StackPanel Words(string title, string? text) { var p = Ui.Column(1, Ui.Text(title, Ui.Body, null, false, true)); if (text != null) p.Children.Add(Ui.Text(text, Ui.Label, T.Secondary, false, true)); p.VerticalAlignment = VerticalAlignment.Center; return p; }
    private static Grid Row(FrameworkElement words, FrameworkElement control) { var g = Ui.Row(16, words, words, control); g.MinHeight = 52; g.Padding = new(16, 9, 16, 9); return g; }
    private static Grid Row(string title, string? text, ToggleSwitch control) { AutomationProperties.SetName(control, title); if (text != null) AutomationProperties.SetHelpText(control, text); return Row(Words(title, text), control); }
    private static Border Card(params UIElement[] rows) { var p = new StackPanel(); foreach (var r in rows) { if (p.Children.Count > 0) p.Children.Add(Ui.Line()); p.Children.Add(r); } return Ui.Box(p, 0); }

    private (FrameworkElement, Action<PeerStatus>) Computer(string id) {
        var icon = new Border { Width = 28 }; var name = Ui.Text(); var place = Ui.Text("", Ui.Label, T.Secondary); var trip = Ui.Text("", Ui.Label, T.Secondary); var words = Ui.Column(1, name, place); words.VerticalAlignment = VerticalAlignment.Center;
        var forget = Ui.Push(Tr("Forget…"), () => { }); var sure = Ui.Text("", Ui.Body, null, true, true); var why = Ui.Text(Tr("The sound between both computers stops. To use it again, connect them anew."), Ui.Body, null, false, true); var yes = Ui.Push(Tr("Forget"), () => { }, true); yes.HorizontalAlignment = HorizontalAlignment.Right; var ask = Ui.Column(8, sure, why, yes); ask.MaxWidth = 300; var flyout = new Flyout { Content = ask, ShouldConstrainToRootBounds = false }; forget.Flyout = flyout; yes.Click += (_, _) => { flyout.Hide(); studio.Edit(s => s.Forget(id)); };
        var row = Ui.Row(12, words, icon, words, trip, forget); row.Height = 60; row.Padding = new(16, 0, 16, 0); var drawn = "";
        return (row, p => {
            if (drawn != p.State.Kind + p.State.Os) { drawn = p.State.Kind + p.State.Os; icon.Child = Ui.Drawing(Stage.Drawing(p.State.Kind, p.State.Os), 26, T.Secondary); } name.Say(p.Name); place.Say(p.Online ? p.Address : Tr("Not reachable")); trip.Say(p is { Online: true, RoundTrip: > 0 } ? Tr("%.1f ms there and back", p.RoundTrip) : ""); sure.Say(Tr("Forget %@?", p.Name)); forget.Named($"{Tr("Forget…")} {p.Name}", false);
        });
    }
    public void Update() {
        showing = true; var s = studio.Settings; peers.Update(studio.Peers); visible.Put(s.Visible); resume.Put(s.Resume); start.Put(studio.Waves.Demo != null || Autostart.On); updates.Put(Updater.Automatic); modes[(int)s.Mode].IsChecked = true;
        news.Say(Updater.Text ?? ""); news.Show(news.Text != ""); check.Content = Updater.Found != null ? Tr("Install…") : Tr("Check for Updates…"); check.IsEnabled = !Updater.Busy; showing = false;
    }
    private string Diagnostics() => string.Join('\n', $"EasyNetworkedAudio {Program.Version}", $"Windows {Environment.OSVersion.Version}", $"Delay mode: {studio.Settings.Mode}", $"Firewall: {(Firewall.Closed ? "closed" : "open")}",
        "Computers: " + string.Join(", ", studio.Peers.Select(p => $"{(p.State.Os == "" ? "?" : p.State.Os)} {(p.Online ? "online" : "offline")}{(p.Wireless ? " Wi-Fi" : "")}")), $"Sending: {studio.Status.Sends.Count(x => x.Running)} of {studio.Settings.Sends.Count}",
        "Receiving: " + string.Join("; ", studio.Status.Receives.Select(r => FormattableString.Invariant($"{r.Latency:F1} ms, {r.Rate} Hz, {r.Gaps} gaps"))));
}

/// The entry in the list that Windows runs at sign-in. Windows' own settings can switch it off again, which the second key says.
public static class Autostart {
    private const string Run = @"Software\Microsoft\Windows\CurrentVersion\Run", Approved = @"Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run", Name = "EasyNetworkedAudio";
    public static bool On { get { using var run = Registry.CurrentUser.OpenSubKey(Run); using var approved = Registry.CurrentUser.OpenSubKey(Approved); return run?.GetValue(Name) != null && !(approved?.GetValue(Name) is byte[] { Length: > 0 } b && (b[0] & 1) != 0); } }
    public static void Set(bool on) {
        using var run = Registry.CurrentUser.CreateSubKey(Run); if (on) run.SetValue(Name, $"\"{Environment.ProcessPath}\" --background"); else run.DeleteValue(Name, false);
        using var approved = Registry.CurrentUser.OpenSubKey(Approved, true); approved?.DeleteValue(Name, false);
    }
}
