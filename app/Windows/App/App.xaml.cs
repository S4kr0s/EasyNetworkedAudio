using System.Reflection;
using System.Runtime.InteropServices;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using static EasyNetworkedAudio.Texts;

namespace EasyNetworkedAudio;

public static class Program {
    public static string? Argument(string name) { var a = Environment.GetCommandLineArgs(); var i = Array.IndexOf(a, name); return i > 0 && i + 1 < a.Length ? a[i + 1] : null; }
    public static bool Has(string name) => Environment.GetCommandLineArgs().Contains(name);
    public static readonly string? Profile = Argument("--profile"); public static readonly string Version = Assembly.GetExecutingAssembly().GetName().Version!.ToString(3);
    public static readonly string? Pictures = Argument("--pictures");

    /// What went wrong last, for a bug report.
    public static void Note(Exception e) { try { File.WriteAllText(Path.Combine(Path.GetTempPath(), "EasyNetworkedAudio-error.txt"), $"{DateTime.Now:O} {Version}\n{e}"); } catch (IOException) { } }

    [STAThread] public static int Main() {
        AppDomain.CurrentDomain.UnhandledException += (_, e) => { if (e.ExceptionObject is Exception x) Note(x); };
        // One copy for each profile. A second start only shows the window of the first; `--quit` ends it (the setup does that).
        var name = @"Local\EasyNetworkedAudio" + (Profile is null ? "" : "-" + Profile); using var show = new EventWaitHandle(false, EventResetMode.AutoReset, name + ".show", out var first); using var quit = new EventWaitHandle(false, EventResetMode.AutoReset, name + ".quit"); using var running = new Mutex(false, name);
        if (Has("--quit")) { if (first) return 0; quit.Set(); try { return running.WaitOne(8000) ? 0 : 1; } catch (AbandonedMutexException) { return 0; } }
        if (Pictures == null) { if (!first) { AllowSetForegroundWindow(-1); show.Set(); return 0; } running.WaitOne(0); }
        WinRT.ComWrappersSupport.InitializeComWrappers();
        Application.Start(_ => { var queue = DispatcherQueue.GetForCurrentThread(); SynchronizationContext.SetSynchronizationContext(new DispatcherQueueSynchronizationContext(queue)); var app = new App();
            if (Pictures == null) { ThreadPool.RegisterWaitForSingleObject(show, (_, _) => queue.TryEnqueue(() => app.ShowWindow()), null, -1, false); ThreadPool.RegisterWaitForSingleObject(quit, (_, _) => queue.TryEnqueue(App.Quit), null, -1, true); } });
        return Environment.ExitCode;
    }
    [DllImport("user32")] private static extern int AllowSetForegroundWindow(int process);
}

public partial class App : Application {
    private Studio studio = null!; private Tray? tray; private FittingWindow? window, settings, pairing, question; private TrayWindow? panel, menu; private Dashboard? dashboard; private SettingsView? settingsView; private AddComputer? addComputer; private Panel? panelView; private static App me = null!; private bool leaving;
    public App() { me = this; InitializeComponent(); DispatcherShutdownMode = DispatcherShutdownMode.OnExplicitShutdown; UnhandledException += (_, e) => Program.Note(e.Exception); }

    protected override async void OnLaunched(LaunchActivatedEventArgs e) {
        T.Use(RequestedTheme == ApplicationTheme.Dark ? ElementTheme.Dark : ElementTheme.Light);
        if (Program.Pictures is { } folder) { try { await Pictures.Draw(folder); } catch (Exception x) { Program.Note(x); } Exit(); return; }
        studio = new(); if (Program.Has("--background") || !Firewall.WillAsk) { Begin(); return; }
        question = new(AddComputer.Question(() => Close(question)), 460, "EasyNetworkedAudio", dialog: true); question.Closed += (_, _) => { question = null; if (leaving) return; Begin(); Firewall.ShowQuestion(Update); }; question.Present();
    }
    private void Begin() {
        tray = new(TogglePanel, ShowMenu); studio.Changed += Update; Updater.Changed += Update; studio.PairingRequested += () => ShowPairing(true); studio.Start(); if (studio.Settings.Peers.Count == 0 || !Program.Has("--background")) ShowWindow();
        var look = DispatcherQueue.GetForCurrentThread().CreateTimer(); look.Interval = TimeSpan.FromSeconds(20); look.Tick += (_, _) => { look.Interval = TimeSpan.FromHours(24); if (Updater.Automatic) _ = Updater.Check(false); }; look.Start();
    }
    public static void Quit() { if (me.leaving) return; me.leaving = true; me.tray?.Dispose(); foreach (var w in new Window?[] { me.panel, me.menu, me.pairing, me.settings, me.window, me.question }) w?.Close(); me.studio.Stop(); me.Exit(); }
    private void Update() {
        if (leaving) return; tray?.Update(studio.Live, studio.Settings.Paused); if (window?.AppWindow.IsVisible == true) dashboard?.Update(); if (settings != null) settingsView?.Update(); if (panel?.AppWindow.IsVisible == true) panelView?.Update();
        if (pairing != null) addComputer?.Update();
    }
    private static void Close(Window? w) { if (w != null) DispatcherQueue.GetForCurrentThread().TryEnqueue(w.Close); }

    public void ShowWindow() {
        if (leaving) return; if (question != null) { question.Present(); return; } panel?.Leave(); if (window == null) {
            var d = dashboard = new(studio, () => ShowPairing(), ShowSettings); var w = window = new(d.View, 820, "EasyNetworkedAudio", d.Tools) { Calm = true }; w.Seen += on => { d.Visible = on; studio.Watch(on); if (on) d.Update(); }; w.Closed += (_, _) => { window = null; dashboard = null; }; d.Update();
        }
        window.Present();
    }
    private void ShowSettings() {
        panel?.Leave(); if (settings == null) { settingsView = new(studio, () => ShowPairing()); settings = new(settingsView.View, 600, Tr("Settings"), limit: 900) { Calm = true }; settings.Closed += (_, _) => settings = null; settingsView.Update(); }
        settings.Present();
    }
    /// Its own small window, because another computer may ask while no window is open.
    private void ShowPairing(bool asked = false) {
        panel?.Leave(); if (pairing == null) {
            if (!asked && studio.Pairing.Phase is not PairPhase.Compare) studio.CancelPairing(); addComputer = new(studio, () => Close(pairing)); pairing = new(addComputer.View, 460, Tr("Add a computer"), dialog: true) { Owner = window };
            pairing.Closed += (_, _) => { pairing = null; if (!leaving) studio.CancelPairing(); }; addComputer.Update();
        }
        pairing.Present();
    }
    private void TogglePanel() {
        if (panel != null && (panel.AppWindow.IsVisible || Environment.TickCount64 - panel.LeftAt < 300)) { panel.Leave(); return; } // the click itself has already taken the focus away
        if (panel == null) { var v = panelView = new(studio, ShowWindow, ShowSettings, () => ShowPairing()); panel = new(v.View, 384, "EasyNetworkedAudio", () => tray!.Place) { Calm = true }; panel.Seen += on => { v.Visible = on; studio.Watch(on); }; }
        panelView!.Update(); panel.Rise();
    }
    private void ShowMenu() {
        panel?.Leave(); menu?.Close(); var list = new StackPanel { Spacing = 2, Padding = new(5) }; TrayWindow? m = null; var rows = new List<Button>();
        void Item(string glyph, string text, Action run) { var t = Ui.Text(text); var b = Ui.Quiet(Ui.Row(12, t, Ui.Symbol(glyph, 15), t), () => { m!.Leave(); run(); }, "MenuRow").Named(text, false); list.Children.Add(b); rows.Add(b); }
        Item(studio.Settings.Paused ? Glyph.Play : Glyph.Pause, studio.Settings.Paused ? Tr("Resume all sound") : Tr("Pause all sound"), () => studio.Edit(s => s.Paused = !s.Paused)); Item("\uE8A7", Tr("Open EasyNetworkedAudio"), ShowWindow); Item("\uE713", Tr("Settings…"), ShowSettings); var line = Ui.Line(); line.Margin = new(-5, 3, -5, 3); list.Children.Add(line); Item("\uE7E8", Tr("Quit"), Quit);
        // The first arrow key shows where we are, the next ones move.
        list.Loaded += (_, _) => rows[0].Focus(FocusState.Programmatic); list.KeyDown += (_, e) => { var way = e.Key == Windows.System.VirtualKey.Down ? 1 : e.Key == Windows.System.VirtualKey.Up ? -1 : 0; if (way == 0) return; e.Handled = true; var at = Math.Max(0, rows.FindIndex(r => r.FocusState != FocusState.Unfocused)); if (rows[at].FocusState == FocusState.Keyboard) at += way; else if (way < 0) at = -1; rows[(at + rows.Count) % rows.Count].Focus(FocusState.Keyboard); };
        menu = m = new(list, 250, "EasyNetworkedAudio", () => tray!.Place); m.Rise();
    }
}
