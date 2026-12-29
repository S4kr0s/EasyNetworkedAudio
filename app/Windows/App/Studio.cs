using System.Diagnostics;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Microsoft.UI.Dispatching;
using static EasyNetworkedAudio.Texts;

namespace EasyNetworkedAudio;

/// What the windows and the tray show, and the only place that changes settings. Lives on the UI thread, like Studio.swift.
public sealed class Studio {
    public Settings Settings { get; private set; } = new();
    public Status Status { get; private set; } = new();
    public Catalog Catalog { get; private set; } = new();
    public Pairing Pairing { get; private set; } = new(PairPhase.Idle);
    public List<Nearby> Nearby { get; private set; } = [];
    public readonly Waves Waves = new(); public string Name = System.Net.Dns.GetHostName(), Kind = IsLaptop() ? "laptop" : "desktop";
    public event Action Changed = () => { }, PairingRequested = () => { };
    private nint hub; private GCHandle self; private readonly DispatcherQueue queue = DispatcherQueue.GetForCurrentThread(); private readonly DispatcherQueueTimer saving, pairing, levels; private int watchers; private bool unsaved;

    public Studio() {
        saving = Every(40, Save, false); pairing = Every(500, LookAround); levels = Every(33, () => Waves.Push(Native.Levels(hub)));
    }
    /// Made-up computers for pictures. Nothing is opened, sent or saved.
    public Studio(Settings s, Status now, Catalog c, Pairing? p = null, List<Nearby>? nearby = null) : this() { Settings = s; Status = now; Catalog = c; Pairing = p ?? Pairing; Nearby = nearby ?? []; }
    private DispatcherQueueTimer Every(int ms, Action run, bool repeat = true) { var t = queue.CreateTimer(); t.Interval = TimeSpan.FromMilliseconds(ms); t.IsRepeating = repeat; t.Tick += (_, _) => { if (hub != 0) run(); }; return t; }

    public unsafe void Start() {
        self = GCHandle.Alloc(this); hub = Native.Start(Program.Profile, Program.Version, &Heard, GCHandle.ToIntPtr(self));
        Settings = Native.Settings(hub); if (!Settings.Resume && !Settings.Paused) Edit(s => s.Paused = true); Read(7); pairing.Start();
    }
    public void Stop() { if (hub == 0) return; Save(); var h = hub; hub = 0; Native.Stop(h); self.Free(); }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])] private static void Heard(nint context, int what) { if (GCHandle.FromIntPtr(context).Target is Studio s) s.queue.TryEnqueue(() => s.Read(what)); }
    private void Read(int what) {
        if (hub == 0) return;
        if ((what & 1) != 0) Status = Native.Status(hub);
        if ((what & 2) != 0) Learn(Native.Settings(hub));
        if ((what & 4) != 0) Catalog = Native.Devices(hub);
        Changed();
    }

    // ---- Settings

    public void Edit(Action<Settings> change) { change(Settings); unsaved = true; if (hub != 0) saving.Start(); Changed(); }
    private void Save() { if (!unsaved) return; unsaved = false; saving.Stop(); Native.Apply(hub, Settings); }
    /// Takes over only what the hub found out while something of ours is still on its way to it.
    private void Learn(Settings now) {
        if (!unsaved) { Settings = now; return; }
        foreach (var p in now.Peers) { var i = Settings.Peers.FindIndex(x => x.Id == p.Id); if (i >= 0) Settings.Peers[i] = p; }
        foreach (var (id, time) in now.Answered) if (time > Settings.Answered.GetValueOrDefault(id)) { Settings.Answered[id] = time; foreach (var r in now.Receives.Where(r => $"{r.Peer}:{r.Stream}" == id)) { var mine = Settings.Receive(r.Peer, r.Stream); mine.Output = r.Output; mine.Pair = r.Pair; Settings.Set(mine); } }
    }

    // ---- Routes

    public void AddSource(string id) => Edit(s => { if (s.FreeStream is { } n) s.Sends.Add(new() { Id = n, Source = id, Right = Port(id)?.Channels == 1 ? 0 : 1, Targets = [.. s.Peers.Select(p => p.Id)] }); });
    public void Choose(string source, int id) => Edit(id, r => { r.Source = source; r.Left = 0; r.Right = Port(source)?.Channels == 1 ? 0 : 1; r.Mute = false; });
    public void Edit(int id, Action<SendRoute> change) => Edit(s => { if (s.Sends.Find(r => r.Id == id) is { } r) change(r); });
    public void Edit(string peer, int stream, Action<ReceiveRoute> change) => Edit(s => { var r = s.Receive(peer, stream); change(r); s.Set(r); });
    public void Play(int stream, string output, string peer) { if (hub != 0) Native.Ask(hub, peer, stream, output); }

    public Port? Port(string id) => Catalog.Inputs.Find(p => string.Equals(p.Id, id, StringComparison.OrdinalIgnoreCase));
    public Port? Output(string id) => Catalog.Outputs.Find(p => p.Id == id);
    public PeerStatus Peer(string id) => Status.Peers.Find(p => p.Id == id) ?? new() { Id = id, Name = Settings.Peers.Find(p => p.Id == id)?.Name ?? "" };
    public List<PeerStatus> Peers => [.. Settings.Peers.Select(p => Peer(p.Id))];
    public bool Running(int send) => Status.Sends.Any(s => s.Id == send && s.Running);
    /// Why a sound takes longer than it could, for the line below it.
    public static string? Slower(PeerState.Slow? s) => s?.Why switch { "app" when s.Output != "" => Tr("Slower because %1$@ plays on %2$@", s.App, s.Output), "output" => Tr("Slower because of the output %@", s.Output), "single" => Tr("Slower because only one app is sent"), "driver" => Tr("Slower until the virtual microphone is installed or updated"), _ => null };
    public string? Slower(SendRoute r) => r.On && !Settings.Paused && Status.Sends.Find(s => s.Id == r.Id) is { Running: true } s ? Slower(s.Slow) : null;
    public string? Problem(SendRoute r) => r.On && !Settings.Paused && Status.Sends.Find(s => s.Id == r.Id)?.Error is { } e ? Reported(e) : null;
    /// From sound here to sound there, or the other way round; the longer one counts.
    public double? Latency(PeerStatus p) => Status.Receives.Where(r => r.Peer == p.Id && r.Running).Select(r => r.Latency).Concat(p.State.Playing.Select(x => x.Ms)).Where(x => x > 0).Select(x => (double?)x).Max();
    public bool Sends(PeerStatus p) => p.Online && Settings.Sends.Any(s => s.Targets.Contains(p.Id) && Running(s.Id));
    public bool Live => Status.Receives.Any(r => r.Running) || Status.Sends.Any(s => s.Running);

    // ---- Pairing

    public void Pair(string address) { Pairing = new(PairPhase.Calling); if (hub != 0) Native.Pair(hub, address); Changed(); }
    public void AcceptPairing() { if (hub != 0) { Native.Accept(hub); LookAround(); } }
    public void CancelPairing() { if (hub != 0) Native.Cancel(hub); Pairing = new(PairPhase.Idle); Changed(); }
    private void LookAround() {
        var step = Native.PairingNow(hub); var near = Native.Nearby(hub); var before = Pairing; var same = near.SequenceEqual(Nearby); Nearby = near;
        if (step == before || (before.Phase == PairPhase.Done && step.Phase == PairPhase.Idle)) { if (!same) Changed(); return; } // "done" stays until the person has read it
        if (step.Phase == PairPhase.Done) {
            Save(); var known = Settings.Peers.Select(p => p.Id).ToHashSet(); Native.KeepPairing(hub); Settings = Native.Settings(hub); // from here on every change of ours includes the new computer
            // The first one gets the system's sound as a suggestion, switched off.
            void First() { if (Settings.Peers.Find(p => !known.Contains(p.Id)) is not { } made) return; Changed -= First; if (Settings.Sends.Count == 0) Edit(s => s.Sends.Add(new() { Id = 0, Source = EasyNetworkedAudio.Port.System, Targets = [made.Id], On = false })); }
            Changed += First;
        }
        Pairing = step; Changed(); if (step is { Phase: PairPhase.Compare, Incoming: true }) PairingRequested();
    }

    /// Levels are read only while something shows them.
    public void Watch(bool on) { watchers = Math.Max(0, watchers + (on ? 1 : -1)); if (watchers > 0) levels.Start(); else levels.Stop(); }

    [DllImport("powrprof")] private static extern int PowerDeterminePlatformRoleEx(uint version);
    private static bool IsLaptop() => PowerDeterminePlatformRoleEx(2) is 2 or 8;
}

/// Peaks of the last two seconds, so the drawing can let them travel along the cable.
public sealed class Waves {
    private sealed class Track { public readonly List<double> Times = [], Values = []; public float Peak; }
    private readonly Dictionary<string, Track> tracks = [];
    public event Action Changed = () => { };
    /// Frozen time and invented sound for pictures.
    public double? Demo;
    public static double Now => Stopwatch.GetTimestamp() / (double)Stopwatch.Frequency;
    private static double Loudness(float peak) => Math.Clamp((20 * Math.Log10(Math.Max(peak, 1e-6)) + 54) / 50, 0, 1);

    public void Push(List<(string Id, float Left, float Right)> now) {
        var time = Now; foreach (var gone in tracks.Keys.Except(now.Select(x => x.Id)).ToList()) tracks.Remove(gone);
        foreach (var (id, l, r) in now) {
            if (!tracks.TryGetValue(id, out var t)) tracks[id] = t = new(); var peak = Math.Max(l, r); t.Peak = Math.Max(peak, t.Peak * 0.8f);
            t.Times.Add(time); t.Values.Add(Math.Max(Loudness(peak), (t.Values.Count > 0 ? t.Values[^1] : 0) * 0.86)); if (t.Times.Count > 80) { t.Times.RemoveRange(0, 16); t.Values.RemoveRange(0, 16); }
        }
        Changed();
    }
    public double Decibels(string id) => Demo != null ? -14 : tracks.TryGetValue(id, out var t) ? 20 * Math.Log10(Math.Max(t.Peak, 1e-6)) : -120;
    public double Value(string id, double time) {
        if (Demo != null) { var x = time * 5 + id.Aggregate(7, (a, c) => (a * 31 + c) & 0xffff) % 7; return Math.Clamp(0.55 + 0.3 * Math.Sin(x) + 0.25 * Math.Sin(x * 2.3 + 1), 0.1, 1); }
        if (!tracks.TryGetValue(id, out var t) || t.Times.Count == 0) return 0; var i = t.Times.Count - 1; if (time >= t.Times[i]) return t.Values[i];
        while (i > 0 && t.Times[i - 1] > time) i--; if (i == 0) return 0;
        double a = t.Times[i - 1], b = t.Times[i], k = b > a ? (time - a) / (b - a) : 0; return t.Values[i - 1] + (t.Values[i] - t.Values[i - 1]) * k;
    }
}
