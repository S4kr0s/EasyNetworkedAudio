using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace EasyNetworkedAudio;

// settings.json and the hub's status, as ena_hub.h describes them. The names are the same as in app/Core/Settings.swift.
[JsonConverter(typeof(JsonStringEnumConverter<Mode>))] public enum Mode { [JsonStringEnumMemberName("fastest")] Fastest, [JsonStringEnumMemberName("balanced")] Balanced, [JsonStringEnumMemberName("steady")] Steady }
public sealed class Peer {
    public byte[] Key { get; set; } = []; public string Computer { get; set; } = ""; public string Name { get; set; } = ""; public string Address { get; set; } = "";
    [JsonIgnore] public string Id => id ??= Native.PeerHandle(Key).ToString("x16"); private string? id;
}
public sealed class SendRoute { public int Id { get; set; } public string Source { get; set; } = ""; public int Left { get; set; } public int Right { get; set; } = 1; public bool Mute { get; set; } public List<string> Targets { get; set; } = []; public bool On { get; set; } = true; }
public sealed class ReceiveRoute { public string Peer { get; set; } = ""; public int Stream { get; set; } public string Output { get; set; } = Port.DefaultOutput; public int Pair { get; set; } public double Volume { get; set; } = 1; public bool On { get; set; } = true; }
public sealed class Settings {
    public string Computer { get; set; } = ""; public Mode Mode { get; set; } = Mode.Balanced; public bool Visible { get; set; } = true; public bool Resume { get; set; } = true; public bool Paused { get; set; } public int Port { get; set; }
    public List<Peer> Peers { get; set; } = []; public List<SendRoute> Sends { get; set; } = []; public List<ReceiveRoute> Receives { get; set; } = []; public Dictionary<string, double> Answered { get; set; } = [];

    public ReceiveRoute Receive(string peer, int stream) => Receives.FirstOrDefault(r => r.Peer == peer && r.Stream == stream) ?? new() { Peer = peer, Stream = stream };
    public void Set(ReceiveRoute r) { Receives.RemoveAll(x => x.Peer == r.Peer && x.Stream == r.Stream); Receives.Add(r); }
    public void Forget(string peer) {
        Peers.RemoveAll(p => p.Id == peer); Receives.RemoveAll(r => r.Peer == peer); foreach (var s in Sends) s.Targets.Remove(peer);
        foreach (var k in Answered.Keys.Where(k => k.StartsWith(peer)).ToList()) Answered.Remove(k);
    }
    [JsonIgnore] public int? FreeStream { get { for (var n = 0; n < Native.MaxStreams; n++) if (Sends.All(s => s.Id != n)) return n; return null; } }
}

public sealed record Port(string Id, string Name, string Kind, int Channels, int Rate) { public const string DefaultOutput = "default", System = "system"; [JsonIgnore] public bool IsTap => Kind is "system" or "app"; }
public sealed class Catalog { public List<Port> Inputs { get; set; } = []; public List<Port> Outputs { get; set; } = []; }
public sealed class PeerState {
    public sealed record Named(string Id, string Name, string Kind); public sealed record Slow(string Why = "", string App = "", string Output = ""); public sealed record Stream(int Id, string Name, string Kind, Slow? Slow = null); public sealed record Play(int Stream, string Output, double Ms);
    public string Name { get; set; } = ""; public string Os { get; set; } = ""; public string Kind { get; set; } = "desktop";
    public List<Stream> Streams { get; set; } = []; public List<Named> Outputs { get; set; } = []; public List<Play> Playing { get; set; } = []; public List<int> Muted { get; set; } = [];
}
public sealed class PeerStatus { public string Id { get; set; } = ""; public string Name { get; set; } = ""; public string Address { get; set; } = ""; public bool Online { get; set; } public bool Wireless { get; set; } public double RoundTrip { get; set; } public List<int> Incoming { get; set; } = []; public PeerState State { get; set; } = new(); }
public sealed class SendStatus { public int Id { get; set; } public bool Running { get; set; } public string? Error { get; set; } public PeerState.Slow? Slow { get; set; } }
public sealed class ReceiveStatus { public string Peer { get; set; } = ""; public int Stream { get; set; } public bool Running { get; set; } public int Rate { get; set; } public double Latency { get; set; } public long Gaps { get; set; } public string? Error { get; set; } [JsonIgnore] public string Id => $"{Peer}:{Stream}"; }
public sealed class Status { public List<PeerStatus> Peers { get; set; } = []; public List<SendStatus> Sends { get; set; } = []; public List<ReceiveStatus> Receives { get; set; } = []; public string? NetworkError { get; set; } }
public sealed class Release { public sealed class Asset { public string Name { get; set; } = ""; [JsonPropertyName("browser_download_url")] public string Url { get; set; } = ""; } [JsonPropertyName("tag_name")] public string Tag { get; set; } = ""; public List<Asset> Assets { get; set; } = []; }

[JsonSourceGenerationOptions(PropertyNamingPolicy = JsonKnownNamingPolicy.CamelCase)]
[JsonSerializable(typeof(Settings)), JsonSerializable(typeof(Catalog)), JsonSerializable(typeof(Status)), JsonSerializable(typeof(Release))]
internal sealed partial class Json : JsonSerializerContext;

public enum PairPhase { Idle, Calling, Compare, Waiting, Done, Failed }
public sealed record Pairing(PairPhase Phase, bool Incoming = false, string Name = "", string Code = "");
public sealed record Nearby(string Name, string Address, bool Paired);

/// ena.dll. Layouts come from packages/core/include/ena.h and Native/include/ena_hub.h.
internal static unsafe partial class Native {
    public const int MaxStreams = 8;
    [InlineArray(64)] private struct Text { private byte first; public override readonly string ToString() { ReadOnlySpan<byte> s = this; var end = s.IndexOf((byte)0); return Encoding.UTF8.GetString(end < 0 ? s : s[..end]); } }
    [InlineArray(8)] private struct Digits { private byte first; }
    [InlineArray(32)] private struct Secret { private byte first; }
    [InlineArray(24)] private struct LevelId { private byte first; public override readonly string ToString() { ReadOnlySpan<byte> s = this; var end = s.IndexOf((byte)0); return Encoding.UTF8.GetString(end < 0 ? s : s[..end]); } }
    [StructLayout(LayoutKind.Sequential)] private struct RawPeer { public ulong Id; public Secret Key; public Text Name, Address; }
    [StructLayout(LayoutKind.Sequential)] private struct RawPairing { public int Phase; public byte Incoming; public Text Name; public Digits Code; public RawPeer Peer; }
    [StructLayout(LayoutKind.Sequential)] private struct RawNearby { public ulong Id; public Text Name, Address; public byte Paired; }
    [StructLayout(LayoutKind.Sequential)] private struct RawLevel { public LevelId Id; public float Left, Right; }

    [LibraryImport("ena", EntryPoint = "ena_hub_start", StringMarshalling = StringMarshalling.Utf8)] public static partial nint Start(string? profile, string version, delegate* unmanaged[Cdecl]<nint, int, void> changed, nint context);
    [LibraryImport("ena", EntryPoint = "ena_hub_stop")] public static partial void Stop(nint hub);
    [LibraryImport("ena", EntryPoint = "ena_hub_engine")] private static partial nint Engine(nint hub);
    [LibraryImport("ena", EntryPoint = "ena_hub_settings")] private static partial int ReadSettings(nint hub, byte* to, int capacity);
    [LibraryImport("ena", EntryPoint = "ena_hub_devices")] private static partial int ReadDevices(nint hub, byte* to, int capacity);
    [LibraryImport("ena", EntryPoint = "ena_hub_status")] private static partial int ReadStatus(nint hub, byte* to, int capacity);
    [LibraryImport("ena", EntryPoint = "ena_hub_apply")] private static partial byte Apply(nint hub, byte[] json, int length);
    [LibraryImport("ena", EntryPoint = "ena_hub_keep_pairing")] public static partial byte KeepPairing(nint hub);
    [LibraryImport("ena", EntryPoint = "ena_hub_ask", StringMarshalling = StringMarshalling.Utf8)] public static partial void Ask(nint hub, string peer, int stream, string output);
    [LibraryImport("ena", EntryPoint = "ena_hub_levels")] private static partial int ReadLevels(nint hub, RawLevel* to, int capacity);
    [LibraryImport("ena", EntryPoint = "ena_pair_start", StringMarshalling = StringMarshalling.Utf8)] private static partial void PairStart(nint engine, string address);
    [LibraryImport("ena", EntryPoint = "ena_pair_accept")] private static partial void PairAccept(nint engine);
    [LibraryImport("ena", EntryPoint = "ena_pair_cancel")] private static partial void PairCancel(nint engine);
    [LibraryImport("ena", EntryPoint = "ena_pair_status")] private static partial void PairStatus(nint engine, RawPairing* to);
    [LibraryImport("ena", EntryPoint = "ena_nearby_list")] private static partial int NearbyList(nint engine, RawNearby* to, int capacity);
    [LibraryImport("ena", EntryPoint = "ena_peer_handle")] private static partial ulong Handle(byte[] key);

    public static ulong PeerHandle(byte[] key) => key.Length == 32 ? Handle(key) : 0;
    private static byte[] Read(nint hub, delegate*<nint, byte*, int, int> from) {
        var b = new byte[8192]; for (;;) { int n; fixed (byte* p = b) n = from(hub, p, b.Length); if (n <= b.Length) return b[..n]; b = new byte[n + 1024]; }
    }
    public static Settings Settings(nint hub) => JsonSerializer.Deserialize(Read(hub, &ReadSettings), Json.Default.Settings)!;
    public static Catalog Devices(nint hub) => JsonSerializer.Deserialize(Read(hub, &ReadDevices), Json.Default.Catalog)!;
    public static Status Status(nint hub) => JsonSerializer.Deserialize(Read(hub, &ReadStatus), Json.Default.Status)!;
    public static void Apply(nint hub, Settings s) { var b = JsonSerializer.SerializeToUtf8Bytes(s, Json.Default.Settings); Apply(hub, b, b.Length); }
    public static List<(string Id, float Left, float Right)> Levels(nint hub) {
        var raw = stackalloc RawLevel[136]; var n = ReadLevels(hub, raw, 136); var list = new List<(string, float, float)>(n);
        for (var i = 0; i < n; i++) { var id = raw[i].Id.ToString(); list.Add((id.Contains(':') ? id : "send " + id, raw[i].Left, raw[i].Right)); } return list;
    }
    public static void Pair(nint hub, string address) => PairStart(Engine(hub), address);
    public static void Accept(nint hub) => PairAccept(Engine(hub));
    public static void Cancel(nint hub) => PairCancel(Engine(hub));
    public static Pairing PairingNow(nint hub) {
        RawPairing p; PairStatus(Engine(hub), &p); var code = Encoding.ASCII.GetString((byte*)&p.Code, 6); var phase = (PairPhase)p.Phase;
        return phase == PairPhase.Idle || (phase == PairPhase.Calling && p.Incoming != 0) ? new(PairPhase.Idle) : new(phase, p.Incoming != 0, p.Name.ToString(), code);
    }
    public static List<Nearby> Nearby(nint hub) {
        var raw = stackalloc RawNearby[32]; var n = NearbyList(Engine(hub), raw, 32); var list = new List<Nearby>();
        for (var i = 0; i < n; i++) list.Add(new(raw[i].Name.ToString(), raw[i].Address.ToString(), raw[i].Paired != 0)); return [.. list.OrderBy(x => x.Name, StringComparer.CurrentCultureIgnoreCase)];
    }
}
