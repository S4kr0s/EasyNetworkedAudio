using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Windows.Graphics.Imaging;
using static EasyNetworkedAudio.Texts;

namespace EasyNetworkedAudio;

/// `--pictures <folder>` draws the windows with made-up computers into PNG files. The window they are drawn in stays outside of every screen.
public static class Pictures {
    private static Window host = null!; private static readonly Grid paper = new() { HorizontalAlignment = HorizontalAlignment.Left, VerticalAlignment = VerticalAlignment.Top };

    public static async Task Draw(string folder) {
        Directory.CreateDirectory(folder); host = new() { Content = new Grid { Children = { paper } } }; host.AppWindow.IsShownInSwitchers = false; host.AppWindow.MoveAndResize(new(-20000, -20000, 2400, 3200)); host.AppWindow.Show(false);
        foreach (var look in new[] { ElementTheme.Dark, ElementTheme.Light }) {
            var name = look == ElementTheme.Dark ? "dark" : "light"; paper.RequestedTheme = look; T.Use(look);
            async Task Main(string file, Studio s) { var d = new Dashboard(s, () => { }, () => { }); d.Update(); d.Visible = true; d.Stage.Sharpness = 2; await Save(Framed("EasyNetworkedAudio", d.View, 820, d.Tools), $"{folder}/{file}-{name}.png"); }
            async Task Small(string file, Studio s) { var p = new Panel(s, () => { }, () => { }, () => { }); p.Update(); p.Visible = true; p.Stage.Sharpness = 2; p.View.Width = 384; var b = new Border { Child = p.View, Background = T.Window, CornerRadius = new(8), BorderBrush = T.HairlineStrong, BorderThickness = new(1) }; await Save(new Border { Child = b, Padding = new(16), Background = new LinearGradientBrush { EndPoint = new(1, 1), GradientStops = { new() { Color = Microsoft.UI.Colors.Teal }, new() { Color = Microsoft.UI.Colors.Indigo, Offset = 1 } } } }, $"{folder}/{file}-{name}.png"); }
            async Task Pair(string file, Studio s) { var a = new AddComputer(s, () => { }); a.Update(); await Save(Framed(Tr("Add a computer"), a.View, 460, dialog: true), $"{folder}/{file}-{name}.png"); }
            await Main("window-two", Demo(1)); await Main("window-many", Demo(3)); await Main("window-idle", Demo(1, false)); await Main("window-empty", Demo(0)); await Small("panel-two", Demo(1)); await Small("panel-many", Demo(3)); await Small("panel-empty", Demo(0));
            await Save(Framed("", AddComputer.Question(() => { }), 460, dialog: true), $"{folder}/firewall-{name}.png"); await Pair("add", Demo(0, nearby: true)); await Pair("code", Demo(0, pairing: new(PairPhase.Compare, true, "MacBook Pro", "493817"))); await Pair("done", Demo(0, pairing: new(PairPhase.Done, true, "MacBook Pro", "493817"))); var v = new SettingsView(Demo(2), () => { }); v.Update(); await Save(Framed(Tr("Settings"), v.View, 600), $"{folder}/settings-{name}.png");
        }
    }
    private static Grid Framed(string title, FrameworkElement body, double width, UIElement? tools = null, bool dialog = false) {
        var name = Ui.Text(dialog ? "" : title, Ui.Label); var bar = Ui.Row(12, name, new Image { Width = 16, Height = 16, Source = new BitmapImage(new Uri(Path.Combine(AppContext.BaseDirectory, "app.ico"))) }, name, tools ?? new Grid(), Ui.Symbol("\uE921", 10), Ui.Symbol("\uE922", 10, T.Disabled), Ui.Symbol("\uE8BB", 10)); bar.Height = 48; bar.Padding = new(16, 0, 18, 0); bar.ColumnSpacing = 14;
        foreach (var i in Enumerable.Range(3, 3)) ((FrameworkElement)bar.Children[i]).Margin = new(i == 3 ? 6 : 10, 0, 6, 0); if (dialog) foreach (var i in new[] { 0, 3, 4 }) bar.Children[i].Show(false); var g = new Grid { Width = width, Background = T.Window }; g.RowDefinitions.Add(new() { Height = GridLength.Auto }); g.RowDefinitions.Add(new()); Grid.SetRow(body, 1); g.Children.Add(bar); g.Children.Add(body); return g;
    }
    private static async Task Save(FrameworkElement what, string file) {
        what.RenderTransform = new ScaleTransform { ScaleX = 2, ScaleY = 2 }; what.HorizontalAlignment = HorizontalAlignment.Left; what.VerticalAlignment = VerticalAlignment.Top; paper.Children.Clear(); paper.Children.Add(what); for (var i = 0; i < 6; i++) { what.UpdateLayout(); await Task.Delay(60); }
        var to = new RenderTargetBitmap(); paper.Width = what.ActualWidth * 2; paper.Height = what.ActualHeight * 2; paper.UpdateLayout(); await Task.Delay(60); await to.RenderAsync(paper); var pixels = System.Runtime.InteropServices.WindowsRuntime.WindowsRuntimeBufferExtensions.ToArray(await to.GetPixelsAsync()); using var stream = new Windows.Storage.Streams.InMemoryRandomAccessStream();
        var encoder = await BitmapEncoder.CreateAsync(BitmapEncoder.PngEncoderId, stream); encoder.SetPixelData(BitmapPixelFormat.Bgra8, BitmapAlphaMode.Premultiplied, (uint)to.PixelWidth, (uint)to.PixelHeight, 192, 192, pixels); await encoder.FlushAsync(); using var f = File.Create(file); await stream.AsStreamForRead().CopyToAsync(f);
    }

    private static Studio Demo(int count, bool live = true, Pairing? pairing = null, bool nearby = false) {
        var s = new Settings { Mode = Mode.Fastest }; var now = new Status(); var c = new Catalog { Inputs = [new("system", "System audio", "system", 2, 48000), new("app:Spotify.exe", "Spotify", "app", 2, 48000), new("usb", "USB Microphone", "input", 2, 48000)], Outputs = [new("default", "Speakers", "default", 2, 48000), new("hp", "Headphones", "speaker", 2, 48000)] };
        var all = new[] { ("MacBook Pro", "laptop", "macos", false, 47.6), ("Mac mini", "mini", "macos", false, 49.8), ("Living Room", "desktop", "windows", true, 58.2) };
        for (var n = 0; n < count; n++) {
            var x = all[n]; var peer = new Peer { Key = [.. Enumerable.Range(n, 32).Select(i => (byte)i)], Name = x.Item1, Address = $"192.168.1.{20 + n}" }; s.Peers.Add(peer); var ms = live ? x.Item5 : 0;
            now.Peers.Add(new() { Id = peer.Id, Name = x.Item1, Address = peer.Address, Online = true, Wireless = x.Item4, RoundTrip = 0.6, Incoming = n < 2 && live ? [0] : [], State = new() { Name = x.Item1, Kind = x.Item2, Os = x.Item3, Outputs = [new("default", "Speakers", "default"), new("hp", "Headphones", "speaker")], Streams = [n == 0 ? new(0, "USB Microphone", "input") : new(0, "Spotify", "app", new("single"))], Playing = live ? [new(0, "default", ms), new(1, "hp", ms)] : [] } });
            if (n < 2 && live) { now.Receives.Add(new() { Peer = peer.Id, Running = true, Latency = ms - 0.2, Rate = 48000 }); if (n == 0) s.Set(new() { Peer = peer.Id, Output = "hp" }); }
        }
        if (count > 0) { s.Sends.Add(new() { Source = "system", Targets = [.. s.Peers.Select(p => p.Id)], On = live }); now.Sends.Add(new() { Running = live, Slow = count > 1 ? new("app", "Discord", "Headphones (Oculus)") : null }); }
        if (count > 2) { s.Sends.Add(new() { Id = 1, Source = "app:Spotify.exe", Targets = [s.Peers[1].Id] }); now.Sends.Add(new() { Id = 1, Running = true, Slow = new("single") }); }
        var studio = new Studio(s, now, c, pairing, nearby ? [new("MacBook Pro", "192.168.1.20", false), new("Mac mini", "192.168.1.21", false)] : null) { Name = "Studio PC", Kind = "desktop" }; studio.Waves.Demo = 3.37; return studio;
    }
}
