using Microsoft.UI;
using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Markup;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using Windows.UI;
using Windows.UI.ViewManagement;

namespace EasyNetworkedAudio;

/// EasyKit's colours (EasyTokens) on Windows' own surfaces. The brushes stay the same objects; a change of the look only changes their colours.
public static class T {
    public static readonly SolidColorBrush Window = new(), Card = new(), Well = new(), Tile = new(), Hover = new(), Hairline = new(), HairlineStrong = new(), Groove = new(), Ink = new(), Secondary = new(), Disabled = new(), Accent = new(), Live = new(), Warn = new(), Danger = new(), Send = new(), Receive = new(), SendTint = new(), ReceiveTint = new(), OnTint = new(), Clear = new(Colors.Transparent);
    public static event Action Changed = () => { };
    public static bool Contrast { get; private set; } public static bool Dark { get; private set; }
    public static readonly bool Mica = Microsoft.UI.Composition.SystemBackdrops.MicaController.IsSupported();
    private static readonly UISettings system = new(); private static readonly AccessibilitySettings access = new();
    /// Whether Windows shows movement at all (Settings, Accessibility, Visual effects).
    public static bool Moves => system.AnimationsEnabled;

    public static void Use(ElementTheme look) {
        var dark = Dark = look != ElementTheme.Light; Contrast = access.HighContrast;
        void Set(SolidColorBrush b, uint d, uint l, UIElementType? plain = null) { var v = dark ? d : l; b.Color = Contrast && plain is { } p ? system.UIElementColor(p) : Color.FromArgb((byte)(v >> 24), (byte)(v >> 16), (byte)(v >> 8), (byte)v); }
        Set(Window, 0xFF1C1C1F, 0xFFF4F4F6, UIElementType.Window); Set(Card, 0x0DFFFFFF, 0xB8FFFFFF, UIElementType.Window); Set(Well, 0x0FFFFFFF, 0xA0FFFFFF, UIElementType.Window); Set(Tile, 0x0FFFFFFF, 0x0A000000, UIElementType.ButtonFace); Set(Hover, 0x1CFFFFFF, 0x14000000, UIElementType.Highlight);
        Set(Hairline, 0x14FFFFFF, 0x12000000, UIElementType.WindowText); Set(HairlineStrong, 0x2EFFFFFF, 0x2A000000, UIElementType.WindowText); Set(Groove, 0x66000000, 0x1F000000, UIElementType.GrayText);
        Set(Ink, 0xFFF2F2F2, 0xFF1A1A1A, UIElementType.WindowText); Set(Secondary, 0xFFA3A3A6, 0xFF606063, UIElementType.WindowText); Set(Disabled, 0xFF6E6E70, 0xFFA0A0A2, UIElementType.GrayText);
        Set(Live, 0xFF34C759, 0xFF1A7A33, UIElementType.WindowText); Set(Warn, 0xFFE59A38, 0xFFA35600, UIElementType.WindowText); Set(Danger, 0xFFE5534B, 0xFFC4170C, UIElementType.WindowText); Set(OnTint, 0xFF121212, 0xFFFFFFFF, UIElementType.HighlightText);
        Set(Send, 0xFF4AB8A8, 0xFF0E7A6D, UIElementType.Highlight); Set(Receive, 0xFF8A8CF5, 0xFF5254C4, UIElementType.Highlight); Set(SendTint, 0x294AB8A8, 0x240E7A6D, UIElementType.Window); Set(ReceiveTint, 0x298A8CF5, 0x245254C4, UIElementType.Window);
        Accent.Color = Contrast ? system.UIElementColor(UIElementType.Hotlight) : system.GetColorValue(dark ? UIColorType.AccentLight2 : UIColorType.AccentDark1);
        Changed();
    }
}

/// Short ways to build the few kinds of elements the windows consist of.
public static class Ui {
    public const double Body = 14, Label = 12, Hero = 20;
    private static readonly FontFamily symbols = new("Segoe Fluent Icons, Segoe MDL2 Assets"); // Windows 11, Windows 10

    public static TextBlock Text(string text = "", double size = Body, Brush? ink = null, bool strong = false, bool wrap = false) => new() { Text = text, FontSize = size, Foreground = ink ?? T.Ink, FontWeight = strong ? FontWeights.SemiBold : FontWeights.Normal, TextWrapping = wrap ? TextWrapping.Wrap : TextWrapping.NoWrap, TextTrimming = wrap ? TextTrimming.None : TextTrimming.CharacterEllipsis, VerticalAlignment = VerticalAlignment.Center };
    public static FontIcon Symbol(string glyph, double size = 16, Brush? ink = null) { var i = new FontIcon { Glyph = glyph, FontSize = size, FontFamily = symbols, Foreground = ink ?? T.Ink, VerticalAlignment = VerticalAlignment.Center }; AutomationProperties.SetAccessibilityView(i, Microsoft.UI.Xaml.Automation.Peers.AccessibilityView.Raw); return i; }
    /// A drawing on a square of 32, in lines like the symbols on the Mac.
    public static Viewbox Drawing(string data, double size, Brush ink, double line = 1.9) {
        var p = WinRT.CastExtensions.As<Microsoft.UI.Xaml.Shapes.Path>(XamlReader.Load($"<Path xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation' Data='{data}' StrokeLineJoin='Round' StrokeStartLineCap='Round' StrokeEndLineCap='Round'/>"));
        p.Stroke = ink; p.StrokeThickness = line; var c = new Canvas { Width = 32, Height = 32 }; c.Children.Add(p); return new() { Width = size, Height = size, Child = c, VerticalAlignment = VerticalAlignment.Center };
    }
    public static StackPanel Column(double spacing, params UIElement[] children) { var p = new StackPanel { Spacing = spacing }; foreach (var c in children) p.Children.Add(c); return p; }
    /// Side by side. `stretch` is the one that takes the room that is left; null puts the room between the first and the rest.
    public static Grid Row(double spacing, UIElement? stretch, params UIElement[] children) {
        var g = new Grid { ColumnSpacing = spacing };
        foreach (var c in children) { g.ColumnDefinitions.Add(new() { Width = c == stretch ? new(1, GridUnitType.Star) : GridLength.Auto }); Grid.SetColumn((FrameworkElement)c, g.ColumnDefinitions.Count - 1); g.Children.Add(c); }
        return g;
    }
    public static Border Line() => new() { Height = 1, Background = T.Hairline };
    public static Border Box(UIElement content, double padding = 16, Brush? fill = null) => new() { Child = content, Padding = new(padding), Background = fill ?? T.Card, BorderBrush = T.Hairline, BorderThickness = new(1), CornerRadius = new(8) };
    public static T0 Named<T0>(this T0 e, string name, bool tip = true) where T0 : DependencyObject { if (AutomationProperties.GetName(e) != name) AutomationProperties.SetName(e, name); if (tip && ToolTipService.GetToolTip(e) as string != name) ToolTipService.SetToolTip(e, name); return e; }
    public static void Show(this UIElement e, bool on) { var v = on ? Visibility.Visible : Visibility.Collapsed; if (e.Visibility != v) e.Visibility = v; }
    public static void Say(this TextBlock t, string text) { if (t.Text != text) t.Text = text; }

    /// Views may be taken out and put back in one go, and then the two events come in any order.
    public static void WhileLoaded(this FrameworkElement e, Action start, Action stop) { var on = false; void Look() { if (e.IsLoaded == on) return; on = !on; if (on) start(); else stop(); } e.Loaded += (_, _) => Look(); e.Unloaded += (_, _) => Look(); }

    // Compiled ahead of time, a plain cast does not know the class of what XAML made itself.
    public static Style Styled(string key) => WinRT.CastExtensions.As<Style>(Application.Current.Resources[key]);
    public static Button Quiet(object content, Action click, string style = "Quiet") { var b = new Button { Content = content, Style = Styled(style), VerticalAlignment = VerticalAlignment.Center }; b.Click += (_, _) => click(); return b; }
    public static Button Tool(string glyph, string name, Action click, double size = 16) => Quiet(Symbol(glyph, size), click, "Tool").Named(name);
    public static Button Push(string text, Action click, bool main = false) { var b = new Button { Content = text, VerticalAlignment = VerticalAlignment.Center }; if (main) b.Style = Styled("AccentButtonStyle"); b.Click += (_, _) => click(); return b; }

    public static ToggleSwitch Switch(Brush? tint, Action<bool> change) {
        var s = new ToggleSwitch { OnContent = "", OffContent = "", MinWidth = 0, MinHeight = 0, Padding = new(0), Margin = new(0, -10, -12, -10), VerticalAlignment = VerticalAlignment.Center }; // the control keeps room for words
        if (tint != null) { foreach (var k in new[] { "ToggleSwitchFillOn", "ToggleSwitchFillOnPointerOver", "ToggleSwitchFillOnPressed", "ToggleSwitchStrokeOn", "ToggleSwitchStrokeOnPointerOver", "ToggleSwitchStrokeOnPressed" }) s.Resources[k] = tint; foreach (var k in new[] { "ToggleSwitchKnobFillOn", "ToggleSwitchKnobFillOnPointerOver", "ToggleSwitchKnobFillOnPressed" }) s.Resources[k] = T.OnTint; }
        s.Toggled += (_, _) => { if (s.Tag == null) change(s.IsOn); }; return s;
    }
    /// Shows a value without taking it for a click.
    public static void Put(this ToggleSwitch s, bool on) { if (s.IsOn == on) return; s.Tag = s; s.IsOn = on; s.Tag = null; }
}

/// WinUI's Border is sealed; a grid with one child can do the same.
public partial class Plate : Grid { protected UIElement Child { set { Children.Clear(); Children.Add(value); } } }

/// Keeps one view for each item of a list, so that menus, focus and sliders survive an update.
public sealed class Rows<Item>(StackPanel panel, Func<Item, string> key, Func<string, (FrameworkElement View, Action<Item> Update)> make, bool lines = false) {
    private readonly Dictionary<string, (FrameworkElement View, Action<Item> Update)> views = []; private string order = "\n";
    public void Update(IReadOnlyList<Item> items) {
        var now = string.Join('\n', items.Select(key)) + items.Count;
        if (now != order) {
            order = now; panel.Children.Clear(); foreach (var gone in views.Keys.Except(items.Select(key)).ToList()) views.Remove(gone);
            foreach (var i in items) { if (!views.TryGetValue(key(i), out var v)) views[key(i)] = v = make(key(i)); if (lines && panel.Children.Count > 0) panel.Children.Add(Ui.Line()); panel.Children.Add(v.View); }
        }
        foreach (var i in items) views[key(i)].Update(i);
    }
}
