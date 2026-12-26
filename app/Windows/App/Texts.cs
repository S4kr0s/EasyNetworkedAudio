using System.Globalization;
using System.Text.RegularExpressions;

namespace EasyNetworkedAudio;

/// English is in the code, German comes from the Mac app's own table (app/Resources/de.lproj). scripts/texts.py finds missing ones.
public static partial class Texts {
    private static readonly Dictionary<string, string> german = [];
    public static readonly CultureInfo Culture = Program.Argument("--language") is { } l ? CultureInfo.GetCultureInfo(l) : CultureInfo.CurrentUICulture;
    static Texts() {
        if (Culture.TwoLetterISOLanguageName != "de") return;
        foreach (Match m in Entry().Matches(File.ReadAllText(Path.Combine(AppContext.BaseDirectory, "de.strings")))) german[Plain(m.Groups[1].Value)] = Plain(m.Groups[2].Value);
    }
    private static string Plain(string s) => s.Replace("\\n", "\n").Replace("\\\"", "\"").Replace("\\\\", "\\");
    [GeneratedRegex("^\"((?:[^\"\\\\]|\\\\.)*)\" = \"((?:[^\"\\\\]|\\\\.)*)\";", RegexOptions.Multiline)] private static partial Regex Entry();
    [GeneratedRegex(@"%(?:(\d)\$)?(?:\.(\d))?(?:@|l*d|f)")] private static partial Regex Hole();

    public static string Tr(string key, params object[] values) {
        var n = 0;
        return Hole().Replace(german.GetValueOrDefault(key, key), m => { var v = values[m.Groups[1].Success ? int.Parse(m.Groups[1].Value) - 1 : n++]; return m.Groups[2].Success ? ((double)v).ToString("F" + m.Groups[2].Value, Culture) : v.ToString() ?? ""; });
    }
    /// ena.dll reports English texts. The only number in them is the port.
    public static string Reported(string text) { var number = Regex.Match(text, @"\d+"); return text.StartsWith("Port ") && number.Success ? Tr("Port %d is in use by another app.", number.Value) : german.GetValueOrDefault(text, text); }
}
