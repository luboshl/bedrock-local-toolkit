using System.ComponentModel;
using System.Globalization;
using System.IO;

namespace MinecraftClient.Launcher;

internal sealed class ToolkitSettings
{
    internal static string FilePath { get; } = Path.Combine(AppContext.BaseDirectory, "bedrock-toolkit.ini");
    internal const string ShortcutHelp =
        "Use A–Z, 0–9, F1–F24, Space, Tab, Insert, Home, End, PageUp, PageDown, Delete or Backspace. " +
        "Each binding must be unique.";

    private const string Zoom = "Zoom";
    private const string Shortcuts = "Shortcuts";
    private const string Fps = "fps_counter";
    private const string TabList = "TabList";
    private const string Compatibility = "Compatibility";
    private const string AllowUnsupported = "AllowUnsupportedGameVersion";
    private readonly List<SettingField> fields = [];
    private readonly string path;

    private ToolkitSettings(string path, IniDocument document)
    {
        this.path = path;
        DiagnosticsEnabled = bool.TryParse(document.Get("Diagnostics", "Enabled"), out var diagnostics) && diagnostics;

        AddShortcut("Zoom (hold)", "Zoom", "T");
        var assigned = new[] { "Zoom", "Nametag", "AlwaysDay", "FullBright", "SafeDetach", "ToggleSneak", "TabList" }
            .Select(key => document.Get(Shortcuts, key)?.Trim().ToUpperInvariant()).ToArray();
        AddShortcut("Client Menu Key", "ClientMenu", assigned.Contains("2") ?
            (assigned.Contains("6") ? "K" : "6") : "2");
        AddShortcut("Nametag", "Nametag", "F7");
        AddShortcut("Always day", "AlwaysDay", "F6");
        AddShortcut("Full Bright", "FullBright", "F8");
        AddShortcut("Safe detach", "SafeDetach", "F10");

        var sneakDefault = "VBNMJHG".Select(key => key.ToString())
            .First(candidate => !ShortcutsFields.Any(field => field.Normalized == candidate));
        AddShortcut("Toggle Sneak (Custom Key)", "ToggleSneak", sneakDefault);
        var tabDefault = new[] { "Y", "TAB", "F4", "F5", "F9", "F11", "F12", "F13", "F14" }
            .First(candidate => !ShortcutsFields.Any(field => field.Normalized == candidate));
        AddShortcut("Tab List (hold)", "TabList", tabDefault);

        var fov = NumberInRange(5, 107.4f);
        // Older presets may exceed the useful projection range. Clamp them
        // on load without rewriting the user's INI or relaxing edit validation.
        static string? ReadPreset(string? text) => text is not null && NumberInRange(0.5f, 140)(text) is { } valid
            ? Math.Clamp(float.Parse(valid, CultureInfo.InvariantCulture), 5, 107.4f).ToString("G", CultureInfo.InvariantCulture)
            : null;
        var legacy = document.Get(Zoom, "Fov");
        var legacyFov = ReadPreset(legacy);
        if (legacy is not null && legacyFov is null)
            Add(Zoom, "Fov", "Legacy FOV fallback (5–107.4°)", "25", fov);
        Add(Zoom, "FirstPersonFov", "First-person FOV (5–107.4°)", legacyFov ?? "25", fov);
        Add(Zoom, "ThirdPersonFov", "Third-person FOV (5–107.4°)", legacyFov ?? "29", fov);
        Add(Zoom, "MinimumFov", "Minimum FOV (5–107.4°)", "5", fov);
        Add(Zoom, "EaseOut", "Ease out", "true", NormalizeBoolean, toggle: true);
        Add(Zoom, "EaseOutStrength", "Ease out strength (1–10)", "7", IntegerInRange(1, 10));
        Add(Zoom, "ShowCurrentFov", "Show current FOV", "false", NormalizeBoolean, toggle: true);
        Add(Zoom, "ZoomInAnimationEnabled", "Enable zoom-in animation", "true", NormalizeBoolean, toggle: true);
        AddDuration("ZoomInDurationMs", "In animation time (1–50 × 10 ms)", LegacyDuration("TransitionDurationMs", "200"));
        Add(Zoom, "ZoomOutAnimationEnabled", "Enable zoom-out animation", "true", NormalizeBoolean, toggle: true);
        AddDuration("ZoomOutDurationMs", "Out animation time (1–50 × 10 ms)", LegacyDuration("ZoomOutDurationAtFov1Ms", "300"));
        var sensitivity = NumberInRange(-50, 50);
        var legacyMiddle = LegacySensitivity(document.Get(Zoom, "SensitivityAtFov45") ?? document.Get(Zoom, "SensitivityAtFov25"), "-10");
        var deepDefault = float.TryParse(legacyMiddle, NumberStyles.Float, CultureInfo.InvariantCulture, out var middle) &&
            middle < -45 ? legacyMiddle : "-45";
        Add(Zoom, "SensitivityOffsetAtFov30", "30 FOV Sensitivity (−50 to 50)", legacyMiddle, sensitivity);
        Add(Zoom, "SensitivityOffsetAtFov1", "1 FOV Sensitivity (−50 to 50)",
            LegacySensitivity(document.Get(Zoom, "SensitivityAtFov1"), deepDefault), sensitivity);
        Add(Zoom, "CameraSmoothingEnabled", "Smooth mouse rotation during Zoom", "false", NormalizeBoolean, toggle: true);
        Add(Zoom, "CameraSmoothingStrength", "Camera smoothing (1–10)", "5", NumberInRange(1, 10));
        Add("nametag", "show_when_hud_hidden", "Show your nametag when the HUD is hidden", "true",
            NormalizeBoolean, toggle: true);
        Add(Fps, "enabled", "Show FPS counter", "false", NormalizeBoolean, toggle: true, invalidFallback: "false");
        Add(Fps, "font_size", "FPS font size (12–48 DIP)", "32", IntegerInRange(12, 48), invalidFallback: "32");
        Add(Fps, "x_position", "FPS X position (0–100%)", "0", IntegerInRange(0, 100), invalidFallback: "0");
        Add(Fps, "y_position", "FPS Y position (0–100%)", "0", IntegerInRange(0, 100), invalidFallback: "0");
        Add(TabList, "Enabled", "Tab List", "false", NormalizeBoolean, toggle: true);
        Add(TabList, "Scale", "Tab List scale (50–200%)", "100", IntegerInRange(50, 200));
        Add(TabList, "X", "Tab List X position (0–100%)", "50", IntegerInRange(0, 100));
        Add(TabList, "Y", "Tab List Y position (0–100%)", "4", IntegerInRange(0, 100));
        Add(TabList, "Opacity", "Tab List opacity (0–100%)", "70", IntegerInRange(0, 100));
        Add(TabList, "BlurStrength", "Tab List blur (0–8)", "3", IntegerInRange(0, 8));
        Add(TabList, "TextSize", "Tab List text size (12–48)", "24", IntegerInRange(12, 48));
        Add(TabList, "AvatarSize", "Tab List avatar size (12–64)", "27", IntegerInRange(12, 64));
        Add(TabList, "RowsPerColumn", "Tab List rows per column (1–8)", "8", IntegerInRange(1, 8));
        Add(TabList, "ShowAvatars", "Show avatars", "true", NormalizeBoolean, toggle: true);
        Add(TabList, "ShowTitle", "Show server title", "true", NormalizeBoolean, toggle: true);
        Add(TabList, "ShowCount", "Show player count", "true", NormalizeBoolean, toggle: true);
        Add(Compatibility, AllowUnsupported, "Allow unsupported game versions (experimental)", "false",
            NormalizeBoolean, toggle: true, invalidFallback: "false");

        void AddDuration(string key, string label, string fallback)
        {
            var raw = document.Get(Zoom, key) ?? fallback;
            var units = IntegerInRange(0, 500)(raw) is { } valid
                ? Math.Max(1, (int.Parse(valid, CultureInfo.InvariantCulture) + 5) / 10).ToString(CultureInfo.InvariantCulture)
                : "";
            fields.Add(new SettingField(Zoom, key, label, units, IntegerInRange(1, 50), false));
        }

        string LegacyDuration(string key, string fallback)
        {
            if (document.Get(Zoom, key) is not { } raw) return fallback;
            return IntegerInRange(1, 10_000)(raw) is { } valid
                ? Math.Min(500, int.Parse(valid, CultureInfo.InvariantCulture)).ToString(CultureInfo.InvariantCulture)
                : "";
        }

        static string LegacySensitivity(string? raw, string fallback)
        {
            if (raw is null) return fallback;
            return NumberInRange(0, 100)(raw) is { } valid
                ? (float.Parse(valid, CultureInfo.InvariantCulture) - 50).ToString("G", CultureInfo.InvariantCulture)
                : "";
        }

        void AddShortcut(string label, string key, string fallback) =>
            Add(Shortcuts, key, label, fallback, NormalizeShortcut);

        void Add(string section, string key, string label, string fallback, Func<string, string?> normalize,
            bool toggle = false, string? invalidFallback = null)
        {
            var stored = document.Get(section, key);
            if (section == Zoom && key is "FirstPersonFov" or "ThirdPersonFov")
                stored = ReadPreset(stored) ?? stored;
            var effective = stored is null ? fallback : normalize(stored) ?? invalidFallback ?? stored;
            fields.Add(new SettingField(section, key, label, effective, normalize, toggle));
        }
    }

    internal static ToolkitSettings Load(string? path = null)
    {
        path ??= FilePath;
        return new ToolkitSettings(path, IniDocument.Load(path));
    }

    internal IEnumerable<SettingField> ShortcutsFields => ForSection(Shortcuts);
    internal IEnumerable<SettingField> ZoomFields => ForSection(Zoom);
    internal IEnumerable<SettingField> NametagFields => ForSection("nametag");
    internal IEnumerable<SettingField> FpsFields => ForSection(Fps);
    internal IEnumerable<SettingField> CompatibilityFields => ForSection(Compatibility);
    internal bool AllowUnsupportedVersion => CompatibilityFields.Single().Checked == true;
    internal bool DiagnosticsEnabled { get; }

    internal bool Validate()
    {
        foreach (var field in fields)
        {
            field.Error = field.Normalized is not null ? "" : field.Section == Shortcuts ?
                "Enter a supported key." : field.IsToggle ? "Choose on or off." :
                "Enter a number in the indicated range. Use a decimal point for fractions.";
        }

        var duplicates = ShortcutsFields.Where(field => field.Normalized is not null)
            .GroupBy(field => field.Normalized).Where(group => group.Count() > 1);
        foreach (var group in duplicates)
            foreach (var field in group)
                field.Error = $"{group.Key} is also used by {string.Join(", ", group.Where(other => other != field).Select(other => other.Label))}.";

        return fields.All(field => field.Error.Length == 0);
    }

    internal ToolkitSettings Save()
    {
        if (!Validate())
            throw new InvalidDataException("Correct the highlighted settings before saving.");

        var document = IniDocument.Load(path);
        var changed = fields.Where(field => field.Normalized != field.Original).ToArray();
        foreach (var field in changed)
        {
            var saved = field.Normalized!;
            if (field.Section == Zoom && field.Key is "ZoomInDurationMs" or "ZoomOutDurationMs")
                saved = (int.Parse(saved, CultureInfo.InvariantCulture) * 10).ToString(CultureInfo.InvariantCulture);
            document.Set(field.Section, field.Key, saved);
        }

        var merged = new ToolkitSettings(path, document);
        if (!merged.Validate())
            throw new InvalidDataException("The INI contains conflicting or invalid settings on disk. Reload Settings to review them before saving.");

        if (changed.Length > 0)
            document.Save();
        return merged;
    }

    private IEnumerable<SettingField> ForSection(string section) => fields.Where(field => field.Section == section);

    private static string? NormalizeBoolean(string value) =>
        bool.TryParse(value.Trim(), out var parsed) ? (parsed ? "true" : "false") : null;

    private static Func<string, string?> NumberInRange(float minimum, float maximum) => value =>
        float.TryParse(value, NumberStyles.Float, CultureInfo.InvariantCulture, out var parsed) &&
        float.IsFinite(parsed) && parsed >= minimum && parsed <= maximum
            ? parsed.ToString("G", CultureInfo.InvariantCulture) : null;

    private static Func<string, string?> IntegerInRange(int minimum, int maximum) => value =>
        int.TryParse(value, NumberStyles.Integer, CultureInfo.InvariantCulture, out var parsed) &&
        parsed >= minimum && parsed <= maximum ? parsed.ToString(CultureInfo.InvariantCulture) : null;

    private static string? NormalizeShortcut(string text)
    {
        var value = text.Trim().ToUpperInvariant();
        if (value.Length == 1 && value[0] is >= 'A' and <= 'Z' or >= '0' and <= '9')
            return value;
        if (value.Length >= 2 && value[0] == 'F' && int.TryParse(value.AsSpan(1), NumberStyles.None,
            CultureInfo.InvariantCulture, out var number) && number is >= 1 and <= 24)
            return $"F{number}";
        return value is "SPACE" or "TAB" or "INSERT" or "HOME" or "END" or "PAGEUP" or "PAGEDOWN" or "DELETE" or "BACKSPACE"
            ? value : null;
    }
}

internal sealed class SettingField(string section, string key, string label, string original,
    Func<string, string?> normalize, bool toggle) : INotifyPropertyChanged
{
    private string error = "";

    public string Section { get; } = section;
    public string Key { get; } = key;
    public string Label { get; } = label;
    public bool IsToggle { get; } = toggle;
    public string Value { get; set; } = original;
    public string Error
    {
        get => error;
        set
        {
            if (value == error)
                return;
            error = value;
            PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(Error)));
        }
    }
    internal string? Original { get; } = normalize(original);
    internal string? Normalized => normalize(Value);

    public bool? Checked
    {
        get => bool.TryParse(Value, out var value) ? value : null;
        set => Value = value.HasValue ? (value.Value ? "true" : "false") : "";
    }

    public event PropertyChangedEventHandler? PropertyChanged;
}
