using System.Diagnostics;
using System.Net.Http.Headers;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text.Json;
using Microsoft.Win32;
using static EasyNetworkedAudio.Texts;

namespace EasyNetworkedAudio;

/// Other computers reach this one only if the Windows firewall has a rule for this program. Adding one needs an administrator, reading them does not.
public static class Firewall {
    private const string Policy = @"SYSTEM\CurrentControlSet\Services\SharedAccess\Parameters\FirewallPolicy\"; private static bool closed, silent; private static long looked = -100_000;
    public static bool Closed { get { if (Environment.TickCount64 - looked > (closed ? 3_000 : 30_000)) { looked = Environment.TickCount64; closed = Look(); } return closed; } }
    /// Windows puts its own question on the screen as soon as the engine opens its port: no rule for this program yet, and nobody switched the questions off.
    public static bool WillAsk { get { looked = -100_000; return Closed && !silent; } }
    /// Open if one of the networks we are in lets us through: each is of a kind (domain, private, public) with its own switch and rules.
    private static bool Look() {
        using var rules = Registry.LocalMachine.OpenSubKey(Policy + "FirewallRules"); if (rules == null) return false; var mine = new List<string[]>();
        foreach (var name in rules.GetValueNames()) {
            if (rules.GetValue(name) is not string r || !r.Contains("|Dir=In|") || !r.Contains("|Active=TRUE|") || !r.Contains("EasyNetworkedAudio.exe|", StringComparison.OrdinalIgnoreCase)) continue; var parts = r.Split('|');
            if (parts.Any(p => p.StartsWith("App=") && string.Equals(Environment.ExpandEnvironmentVariables(p[4..]), Environment.ProcessPath, StringComparison.OrdinalIgnoreCase)) && !parts.Any(p => p.StartsWith("Protocol=") && p != "Protocol=17")) mine.Add(parts);
        }
        bool Rule(string action, string kind) => mine.Any(r => r.Contains("Action=" + action) && (r.Contains("Profile=" + kind) || !r.Any(p => p.StartsWith("Profile=")))); // a block wins over every permission
        bool Guards(string profile) { using var k = Registry.LocalMachine.OpenSubKey(Policy + profile); return k?.GetValue("EnableFirewall") is int and not 0; }
        bool Quiet(string profile) { using var k = Registry.LocalMachine.OpenSubKey(Policy + profile); return k?.GetValue("DisableNotifications") is int and not 0; }
        var now = Kinds(); var here = new[] { (1, "Domain", "DomainProfile"), (2, "Private", "StandardProfile"), (4, "Public", "PublicProfile") }.Where(x => (now & x.Item1) != 0).ToList();
        silent = here.All(x => Quiet(x.Item3) || Rule("Allow", x.Item2) || Rule("Block", x.Item2)); return !here.Any(x => !Guards(x.Item3) || Rule("Allow", x.Item2) && !Rule("Block", x.Item2));
    }
    /// INetFwPolicy2.CurrentProfileTypes, its first own entry after the seven of IDispatch.
    private static unsafe int Kinds() {
        Guid type = new("E2B3C97F-6AE1-41AC-817A-F6F92166D7DD"), policy = new("98325047-C671-4174-8D81-DEFCD3F03186"); nint* o; if (CoCreateInstance(&type, 0, 1, &policy, &o) != 0) return 7; var table = *(nint**)o; int kinds;
        var got = ((delegate* unmanaged<nint*, int*, int>)table[7])(o, &kinds); ((delegate* unmanaged<nint*, uint>)table[2])(o); return got == 0 && kinds != 0 ? kinds : 7;
    }
    [DllImport("ole32")] private static extern unsafe int CoCreateInstance(Guid* type, nint outer, uint where, Guid* wanted, nint** to);
    /// On Windows 10 the question opens behind the window that is in front, and that is ours. `allowed` comes after a yes.
    public static async void ShowQuestion(Action allowed) {
        for (var (n, found) = (0, false); n < 40 && !found; n++) {
            await Task.Delay(200);
            for (nint w = 0; (w = FindWindowExW(0, w, "#32770", null)) != 0;) { GetWindowThreadProcessId(w, out var id); try { using var p = Process.GetProcessById(id); if (p.ProcessName == "rundll32") { SetForegroundWindow(w); found = true; } } catch (ArgumentException) { } }
        }
        for (var n = 0; n < 300; n++) { await Task.Delay(1000); if (!Closed) { allowed(); return; } }
    }
    [DllImport("user32", CharSet = CharSet.Unicode)] private static extern nint FindWindowExW(nint parent, nint after, string type, string? title); [DllImport("user32")] private static extern int GetWindowThreadProcessId(nint window, out int process); [DllImport("user32")] private static extern int SetForegroundWindow(nint window);
    /// Asks Windows for an administrator's yes. Replaces what an earlier "No" to Windows' own question left behind.
    public static async Task Allow() {
        var netsh = Path.Combine(Environment.SystemDirectory, "netsh.exe"); var rule = "advfirewall firewall";
        try { using var p = Process.Start(new ProcessStartInfo(Path.Combine(Environment.SystemDirectory, "cmd.exe"), $"/c \"\"{netsh}\" {rule} delete rule name=all dir=in program=\"{Environment.ProcessPath}\" & \"{netsh}\" {rule} add rule name=EasyNetworkedAudio dir=in action=allow protocol=udp remoteip=localsubnet program=\"{Environment.ProcessPath}\"\"") { UseShellExecute = true, Verb = "runas", WindowStyle = ProcessWindowStyle.Hidden }); if (p != null) await p.WaitForExitAsync(); }
        catch (System.ComponentModel.Win32Exception) { } // the person said no
        looked = -100_000;
    }
}

/// Asks GitHub for the newest release, checks the setup against the SHA-256 next to it, and starts it.
public static class Updater {
    public const string Home = "https://github.com/S4kr0s/EasyNetworkedAudio"; private const string Key = @"Software\EasyNetworkedAudio";
    private static readonly HttpClient web = new() { Timeout = TimeSpan.FromMinutes(10) }; private static string Latest => Program.Argument("--updates") ?? "https://api.github.com/repos/S4kr0s/EasyNetworkedAudio/releases/latest"; // `--updates <address>` is for tests
    public static event Action Changed = () => { }; public static string? Found { get; private set; } public static string? Text { get; private set; } public static bool Busy { get; private set; } private static (string Setup, string Hash) files;
    static Updater() { web.DefaultRequestHeaders.UserAgent.Add(new ProductInfoHeaderValue("EasyNetworkedAudio", Program.Version)); }
    public static bool Automatic { get { using var k = Registry.CurrentUser.OpenSubKey(Key); return k?.GetValue("CheckForUpdates") is not 0; } set { using var k = Registry.CurrentUser.CreateSubKey(Key); k.SetValue("CheckForUpdates", value ? 1 : 0); } }
    private static void Say(string? text, bool busy = false) { Text = text; Busy = busy; Changed(); }
    public static void Pretend(string version) { Found = version; Text = Tr("Version %@ is available.", version); }

    public static async Task Check(bool asked) {
        if (Busy || Found != null) return; Say(asked ? Tr("Looking for updates…") : null, true);
        try {
            var r = JsonSerializer.Deserialize(await web.GetStringAsync(Latest), Json.Default.Release)!; var name = $"EasyNetworkedAudio-{r.Tag.TrimStart('v')}-Setup.exe"; string? Url(string n) => r.Assets.Find(a => a.Name == n)?.Url is { } u && (u.StartsWith(Home + "/releases/download/") || Program.Argument("--updates") != null) ? u : null;
            if (Version.TryParse(r.Tag.TrimStart('v'), out var v) && v > Version.Parse(Program.Version) && Url(name) is { } setup && Url(name + ".sha256") is { } hash) { files = (setup, hash); Found = v.ToString(); Say(Tr("Version %@ is available.", Found)); }
            else Say(asked ? Tr("This is the newest version.") : null);
        } catch (Exception) { Say(asked ? Tr("GitHub could not be reached.") : null); }
    }
    public static async void Install() {
        if (Busy || Found == null || files.Setup == null) return; Say(Tr("Downloading the update…"), true); var folder = Directory.CreateTempSubdirectory("EasyNetworkedAudio-").FullName; var file = Path.Combine(folder, "Setup.exe");
        try {
            var wanted = (await web.GetStringAsync(files.Hash)).Split(' ', '\r', '\n')[0]; using (var from = await web.GetStreamAsync(files.Setup)) using (var to = File.Create(file)) await from.CopyToAsync(to);
            using (var s = File.OpenRead(file)) if (!Convert.ToHexString(await SHA256.HashDataAsync(s)).Equals(wanted, StringComparison.OrdinalIgnoreCase)) { s.Close(); Directory.Delete(folder, true); Say(Tr("The update is damaged and was not installed.")); return; }
            Process.Start(new ProcessStartInfo(file, "/SILENT /UPDATE=1") { UseShellExecute = true }); App.Quit();
        } catch (Exception) { Say(Tr("The update could not be downloaded.")); }
    }
}
