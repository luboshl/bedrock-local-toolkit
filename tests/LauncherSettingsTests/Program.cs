using System.Text;
using MinecraftClient.Launcher;

var directory = Directory.CreateTempSubdirectory();
try
{
    File.WriteAllBytes(Path.Combine(directory.FullName, "GameMod.dll"), []);
    try
    {
        ModuleStartup.RequireAssets(directory.FullName);
        throw new Exception("incomplete toolkit accepted");
    }
    catch (FileNotFoundException ex)
    {
        Check(ex.FileName == "menu-avatar.bmp", "a missing portrait is a startup error");
    }
    File.WriteAllBytes(Path.Combine(directory.FullName, "menu-avatar.bmp"), []);
    ModuleStartup.RequireAssets(directory.FullName);

    var polls = 0;
    Check(ModuleStartup.NeedsStart(() => ++polls < 3, () => false, CancellationToken.None, TimeSpan.FromSeconds(2))
          && polls == 3, "closing waits for actual unload, then permits one fresh start");
    Check(!ModuleStartup.NeedsStart(() => true, () => true, CancellationToken.None, TimeSpan.FromSeconds(2)),
        "an active worker is reused without starting a second one");
    polls = 0;
    Check(!ModuleStartup.NeedsStart(() => true, () => ++polls == 2, CancellationToken.None, TimeSpan.FromSeconds(2)),
        "an initializing worker can finish and be reused");
    try
    {
        ModuleStartup.NeedsStart(() => true, () => false, CancellationToken.None, TimeSpan.FromMilliseconds(100));
        throw new Exception("unresolved shutdown unexpectedly succeeded");
    }
    catch (TimeoutException) { }
    if (OperatingSystem.IsWindows())
    {
        using var active = new EventWaitHandle(false, EventResetMode.ManualReset,
            $@"Local\BedrockLocalToolkit-Active-{Environment.ProcessId}");
        Check(!ModuleStartup.Active(Environment.ProcessId), "a closing session is not ready");
        active.Set();
        Check(ModuleStartup.Active(Environment.ProcessId), "a completed session is ready for reuse");
        active.Reset();
    }

    using var held = new ManualResetEventSlim();
    using var release = new ManualResetEventSlim();
    var gateName = "NoticeTest-" + Guid.NewGuid();
    var inGame = Task.Run(() =>
    {
        using var owner = new Mutex(false, gateName);
        if (!StartupFailure.TryClaim(owner)) return false;
        held.Set();
        try { return release.Wait(TimeSpan.FromSeconds(5)); }
        finally { owner.ReleaseMutex(); }
    });
    using var error = new Mutex(false, gateName);
    Check(held.Wait(TimeSpan.FromSeconds(2)), "a simulated in-game notice owns the claim");
    Check(!StartupFailure.TryClaim(error), "ERROR waits for a preceding notice");
    release.Set();
    Check(await inGame && StartupFailure.TryClaim(error), "ERROR follows the preceding notice");
    error.ReleaseMutex();

    foreach (var scale in new[] { 1.0, 1.5, 2.0 })
    {
        var banner = NoticeLayout.At(-960, 50, 960, 540, 1 / scale, 1 / scale, 1);
        Check(Math.Abs(banner.Height * scale / 1.32 - 36.72) < .001 &&
              Math.Abs((banner.Left + banner.Width / 2) * scale + 480) < .001 &&
              Math.Abs(banner.Top * scale - (50 + .24 * 36.72)) < .001,
            "ERROR matches the native 960x540 panel and top-center anchor at each DPI");
        var moved = NoticeLayout.At(70, 90, 640, 360, 1 / scale, 1 / scale, 0);
        Check(Math.Abs(moved.Width * scale / 4.32 - 36) < .001 &&
              Math.Abs((moved.Top + moved.Height) * scale - 90) < .001 &&
              Math.Abs((moved.Left + moved.Width / 2) * scale - 390) < .001,
            "a moved and resized client uses the physical minimum and starts fully above the top edge");
    }
    var path = Path.Combine(directory.FullName, "bedrock-toolkit.ini");
    var defaults = ToolkitSettings.Load(path);
    Check(defaults.Validate() && !defaults.AllowUnsupportedVersion, "missing INI uses strict defaults");
    Check(Find(defaults.FpsFields, "font_size").Value == "32", "missing FPS font size defaults to 32 pixels");
    Check(Find(defaults.ZoomFields, "ZoomInDurationMs").Value == "75" &&
          Find(defaults.ZoomFields, "ZoomOutDurationMs").Value == "500" &&
          Find(defaults.ZoomFields, "ZoomInAnimationEnabled").Checked == true &&
          Find(defaults.ZoomFields, "ZoomOutAnimationEnabled").Checked == true &&
          Find(defaults.ZoomFields, "SensitivityOffsetAtFov100").Value == "30" &&
          Find(defaults.ZoomFields, "SensitivityOffsetAtFov30").Value == "-20" &&
          Find(defaults.ZoomFields, "SensitivityOffsetAtFov1").Value == "-45" &&
          Find(defaults.ZoomFields, "CameraSmoothingEnabled").Checked == false, "missing Zoom settings use built-in defaults");

    Find(defaults.ZoomFields, "SensitivityOffsetAtFov1").Value = "50";
    Find(defaults.ZoomFields, "SensitivityOffsetAtFov30").Value = "-50";
    Find(defaults.ZoomFields, "ZoomInDurationMs").Value = "0";
    Check(defaults.Validate(), "signed endpoints and zero duration are valid");
    Find(defaults.ZoomFields, "SensitivityOffsetAtFov1").Value = "50.01";
    Check(!defaults.Validate(), "out-of-range sensitivity rejected");

    foreach (var key in new[] { "ZoomInDurationMs", "ZoomOutDurationMs", "TransitionDurationMs", "ZoomOutDurationAtFov1Ms" })
    {
        File.WriteAllText(path, $"[Zoom]\n{key}=-4294967295\n");
        Check(!ToolkitSettings.Load(path).Validate(), "a large negative duration cannot wrap to one millisecond");
    }

    var iniEncoding = new UTF8Encoding(true);
    const string original = """
        [Zoom]
        Fov=19
        FirstPersonFov=22
        [Shortcuts]
        Zoom = t
        zoom=W
        Nametag=F7
        [Compatibility]
        AllowUnsupportedGameVersion=unknown
        [fps_counter]
        enabled=unknown
        font_size=99
        ; auxiliary settings
        [User]
        Favorite=Café menu
        """;
    File.WriteAllText(path, original, iniEncoding);
    var settings = ToolkitSettings.Load(path);
    Check(Find(settings.ZoomFields, "FirstPersonFov").Value == "22" &&
          Find(settings.ZoomFields, "ThirdPersonFov").Value == "19", "legacy FOV applies only to missing values");
    Check(!settings.AllowUnsupportedVersion && Find(settings.FpsFields, "enabled").Checked == false &&
          Find(settings.FpsFields, "font_size").Value == "32", "invalid optional values use their effective fallbacks");

    var zoomKey = Find(settings.ShortcutsFields, "Zoom");
    var nametagKey = Find(settings.ShortcutsFields, "Nametag");
    Check(zoomKey.Value == "T", "the first shortcut occurrence wins");
    zoomKey.Value = "Alt+T";
    Check(!settings.Validate() && zoomKey.Error.Length > 0, "invalid key produces field feedback");
    zoomKey.Value = "f07";
    Check(!settings.Validate() && zoomKey.Error.Length > 0 && nametagKey.Error.Length > 0,
        "aliases for the same virtual key produce feedback on both fields");
    zoomKey.Value = "K";
    var menu = Find(settings.ShortcutsFields, "ClientMenu");
    Check(menu.Value == "K" && !settings.Validate() && menu.Error.Length > 0, "K conflicts with the default menu key");
    menu.Value = "J";
    Check(settings.Validate(), "K can be used after rebinding Client Menu");
    menu.Value = "K";
    zoomKey.Value = "C";
    Find(settings.FpsFields, "font_size").Value = "36";
    File.AppendAllText(path, "\nExternal=kept", iniEncoding);
    settings.Save();
    var bytes = File.ReadAllBytes(path);
    Check(bytes.AsSpan().StartsWith(iniEncoding.Preamble), "save preserves UTF-8 BOM");
    Check(File.ReadAllText(path) == original.Replace("Zoom = t", "Zoom = C").Replace("font_size=99", "font_size=36") +
          "\nExternal=kept", "save updates only edited entries and keeps external edits, duplicate entries, comments and Unicode");
    Check(Find(ToolkitSettings.Load(path).ShortcutsFields, "Zoom").Value == "C", "shortcut survives reopening");

    File.WriteAllText(path, "[Zoom]\r\n[zoom]\r\nFov=12\r\n");
    Check(Find(ToolkitSettings.Load(path).ZoomFields, "FirstPersonFov").Value == "25",
        "conventional INI uses the first section, as Win32 does");
    foreach (var key in new[] { "SensitivityAtFov25", "SensitivityAtFov45" })
    {
        File.WriteAllText(path, $"[Zoom]\n{key}=3\n");
        settings = ToolkitSettings.Load(path);
        Check(settings.Validate() && Find(settings.ZoomFields, "SensitivityOffsetAtFov30").Value == "-47" &&
            Find(settings.ZoomFields, "SensitivityOffsetAtFov1").Value == "-47", "legacy midpoint caps the missing deep default");
        Find(settings.ZoomFields, "SensitivityOffsetAtFov30").Value = "-50";
        settings = settings.Save();
        Check(Find(settings.ZoomFields, "SensitivityOffsetAtFov1").Value == "-47", "signed midpoint edits preserve the imported deep value");
        Find(settings.ZoomFields, "SensitivityOffsetAtFov1").Value = "50";
        Check(Find(settings.Save().ZoomFields, "SensitivityOffsetAtFov1").Value == "50", "explicit deep sensitivity remains independent");
    }
    File.WriteAllText(path, "[Zoom]\nSensitivityAtFov25=3\nSensitivityAtFov1=2.5\nTransitionDurationMs=125\nZoomOutDurationAtFov1Ms=850\n");
    settings = ToolkitSettings.Load(path);
    Check(settings.Validate() && Find(settings.ZoomFields, "SensitivityOffsetAtFov30").Value == "-47" &&
        Find(settings.ZoomFields, "SensitivityOffsetAtFov1").Value == "-47.5" &&
        Find(settings.ZoomFields, "ZoomInDurationMs").Value == "125" &&
        Find(settings.ZoomFields, "ZoomOutDurationMs").Value == "500", "legacy settings preserve units within the new ranges");
    Find(settings.ZoomFields, "SensitivityOffsetAtFov30").Value = "18";
    Find(settings.ZoomFields, "ZoomInAnimationEnabled").Checked = false;
    Find(settings.ShortcutsFields, "ClientMenu").Value = "F12";
    settings = settings.Save();
    Check(Find(settings.ZoomFields, "SensitivityOffsetAtFov30").Value == "18" &&
        Find(settings.ZoomFields, "ZoomInAnimationEnabled").Checked == false &&
        Find(settings.ZoomFields, "ZoomOutAnimationEnabled").Checked == true &&
        Find(settings.ZoomFields, "SensitivityOffsetAtFov1").Value == "-47.5" &&
        Find(settings.ShortcutsFields, "ClientMenu").Value == "F12" && File.ReadAllText(path).Contains("SensitivityAtFov25=3"),
        "new bindings and midpoint persist without overwriting legacy keys");
    foreach (var failure in new Exception[] { new FileNotFoundException("Missing module"),
        new InvalidOperationException("Unsupported package"), new TimeoutException("Initialization timeout") })
    {
        var entries = new List<string>();
        await StartupFailure.ReportAsync(failure, message => { entries.Add(message); return true; },
            () => { entries.Add("ERROR"); return Task.CompletedTask; }, entries.Add);
        Check(entries.Count == 2 && entries[0].Contains(failure.Message) && entries[1] == "ERROR",
            "a failed start logs the cause and displays one error without a modal dialog");
        entries.Clear();
        await StartupFailure.ReportAsync(failure, _ => false,
            () => { entries.Add("ERROR"); return Task.CompletedTask; }, entries.Add);
        Check(entries.SequenceEqual(["ERROR", failure.Message]), "retain the original error when logging fails");
        entries.Clear();
        await StartupFailure.ReportAsync(failure, _ => true,
            () => Task.FromException(new InvalidOperationException()), entries.Add);
        Check(entries.SequenceEqual([failure.Message]), "retain the original error when display fails");
    }
    Console.WriteLine("Launcher settings, relaunch and startup error tests passed.");
}
finally
{
    directory.Delete(recursive: true);
}

static SettingField Find(IEnumerable<SettingField> fields, string key) => fields.Single(field => field.Key == key);

static void Check(bool condition, string description)
{
    if (!condition)
        throw new InvalidOperationException(description);
}
