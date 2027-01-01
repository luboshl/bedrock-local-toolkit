using System.IO;
using System.Text;
using MinecraftClient.Launcher;

var directory = Directory.CreateTempSubdirectory();
try
{
    TestFreshStartup();
    await TestGameWindowWait();
#if WINDOWS
    NoticeArtworkTests.Run();
#endif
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
    try
    {
        ModuleStartup.RequireAssets(directory.FullName);
        throw new Exception("incomplete icon menu accepted");
    }
    catch (FileNotFoundException ex)
    {
        Check(ex.FileName == "menu-icons.png", "a missing icon sheet is a startup error");
    }
    File.WriteAllBytes(Path.Combine(directory.FullName, "menu-icons.png"), []);
    ModuleStartup.RequireAssets(directory.FullName);

    var polls = 0;
    Check(ModuleStartup.NeedsStart(() => ++polls < 3, () => false, CancellationToken.None, TimeSpan.FromSeconds(2))
          && polls == 3, "closing waits for actual unload, then permits one fresh start");
    polls = 0;
    Check(ModuleStartup.NeedsStart(() => ++polls switch
        {
            1 => throw new System.ComponentModel.Win32Exception(299),
            2 => true,
            3 => throw new System.ComponentModel.Win32Exception(24),
            _ => false
        }, () => false, CancellationToken.None, TimeSpan.FromSeconds(2)) && polls == 4,
        "an unloading module can transiently invalidate the list before a fresh start");
    try
    {
        ModuleStartup.NeedsStart(() => throw new System.ComponentModel.Win32Exception(5), () => false,
            CancellationToken.None, TimeSpan.FromSeconds(1));
        throw new Exception("access denial was ignored");
    }
    catch (System.ComponentModel.Win32Exception ex) when (ex.NativeErrorCode == 5) { }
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
        Check(ModuleStartup.HasSession(Environment.ProcessId) && !ModuleStartup.Active(Environment.ProcessId),
            "a closing session is still owned and cannot be treated as an unused load");
        active.Set();
        Check(ModuleStartup.Active(Environment.ProcessId), "a completed session is ready for reuse");
        active.Reset();
        var retired = Task.Run(async () => { await Task.Delay(50); active.Dispose(); });
        Check(!ModuleStartup.Active(Environment.ProcessId, 1000), "a retired worker cannot confirm startup");
        await retired;
        Check(!ModuleStartup.HasSession(Environment.ProcessId), "the launcher releases a retired worker's marker");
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
    await TestNoticePresentation();

    foreach (var scale in new[] { 1.0, 1.25, 1.5, 2.0, 2.5 })
    {
        const double aspect = 3.9;
        var banner = NoticeLayout.At(-960, 50, 960, 540, 1 / scale, 1 / scale, 1, aspect);
        var portrait = NoticeLayout.At(0, 0, 480, 800, 1 / scale, 1 / scale, 1, aspect);
        Check(Math.Abs(portrait.Height * scale / 1.32 - 108) < .001 && portrait.Width * scale < 480 * .92,
            "a 3.9-height measured capsule fits portrait at the full height");
        Check(Math.Abs(banner.Height * scale / 1.32 - 72.9) < .001 &&
              Math.Abs((banner.Left + banner.Width / 2) * scale + 480) < .001 &&
              Math.Abs(banner.Top * scale - (50 + .08 * 72.9)) < .001,
            "ERROR matches the native 960x540 panel and top-center anchor at each DPI");
        foreach (var progress in new[] { 0, .005, .25, .6, .84, .85, 1, .7, .1, 0 })
        {
            var moved = NoticeLayout.At(70, -90, 640, 360, 1 / scale, 1 / scale, progress, aspect);
            var artworkY = (-1.32 + 1.4 * NoticeLayout.Arrival(progress)) * 48.6;
            Check(Math.Abs(moved.Width * scale / aspect - 48.6) < .001 &&
                  Math.Abs((moved.Left + moved.Width / 2) * scale - 390) < .001 &&
                  Math.Abs(moved.Top * scale - (-90 + Math.Max(0, artworkY))) < .001 &&
                  Math.Abs(moved.Height * scale - 1.32 * 48.6) < .001 &&
                  Math.Abs((moved.Top + moved.ArtworkTop) * scale - (-90 + artworkY)) < .001,
                "ERROR slides both ways in a fixed-height viewport inside the moved client");
        }
    }
    var path = Path.Combine(directory.FullName, "bedrock-toolkit.ini");
    var defaults = ToolkitSettings.Load(path);
    Check(defaults.Validate() && !defaults.AllowUnsupportedVersion, "missing INI uses strict defaults");
    Check(Find(defaults.ShortcutsFields, "ClientMenu").Value == "2" &&
          Find(defaults.ShortcutsFields, "TabList").Value == "Y" &&
          Find(defaults.FpsFields, "enabled").Checked == false &&
          Find(defaults.ZoomFields, "EaseOutStrength").Value == "7" &&
          Find(defaults.FpsFields, "x_position").Value == "0" && Find(defaults.FpsFields, "y_position").Value == "0",
          "fresh menu shortcut, easing and HUD positions");
    Check(Find(defaults.FpsFields, "font_size").Value == "32", "missing FPS font size defaults to 32 pixels");
    Check(Find(defaults.ZoomFields, "MinimumFov").Value == "5" &&
          Find(defaults.ZoomFields, "ZoomInDurationMs").Value == "20" &&
          Find(defaults.ZoomFields, "ZoomOutDurationMs").Value == "30" &&
          Find(defaults.ZoomFields, "ZoomInAnimationEnabled").Checked == true &&
          Find(defaults.ZoomFields, "ZoomOutAnimationEnabled").Checked == true &&
          !defaults.ZoomFields.Any(field => field.Key == "SensitivityOffsetAtFov100") &&
          Find(defaults.ZoomFields, "SensitivityOffsetAtFov30").Value == "-10" &&
          Find(defaults.ZoomFields, "SensitivityOffsetAtFov1").Value == "-45" &&
          Find(defaults.ZoomFields, "CameraSmoothingEnabled").Checked == false, "missing Zoom settings use built-in defaults");

    Find(defaults.ZoomFields, "SensitivityOffsetAtFov1").Value = "50";
    Find(defaults.ZoomFields, "SensitivityOffsetAtFov30").Value = "-50";
    Find(defaults.ZoomFields, "ZoomInDurationMs").Value = "0";
    Check(!defaults.Validate(), "the duration editor requires at least one unit");
    Find(defaults.ZoomFields, "ZoomInDurationMs").Value = "25";
    Find(defaults.ZoomFields, "EaseOutStrength").Value = "10";
    Find(defaults.ZoomFields, "MinimumFov").Value = "7.5";
    Find(defaults.FpsFields, "x_position").Value = "100";
    Find(defaults.FpsFields, "y_position").Value = "37";
    Check(defaults.Validate(), "signed endpoints and whole duration units are valid");
    var savedDefaults = defaults.Save();
    Check(File.ReadAllText(path).Contains("ZoomInDurationMs=250") &&
          Find(savedDefaults.ZoomFields, "ZoomInDurationMs").Value == "25" &&
          Find(savedDefaults.ZoomFields, "EaseOutStrength").Value == "10" &&
          Find(savedDefaults.ZoomFields, "MinimumFov").Value == "7.5" &&
          Find(savedDefaults.FpsFields, "x_position").Value == "100" &&
          Find(savedDefaults.FpsFields, "y_position").Value == "37", "new values survive a round trip");
    File.WriteAllText(path, "[Shortcuts]\nClientMenu=Tab\n");
    var legacyTab = ToolkitSettings.Load(path);
    Check(legacyTab.Validate() && Find(legacyTab.ShortcutsFields, "TabList").Value == "Y",
        "legacy shortcuts keep their Tab binding");
    Find(legacyTab.ShortcutsFields, "TabList").Value = "tab";
    Check(!legacyTab.Validate(), "Tab List rejects a duplicate shortcut");
    File.WriteAllText(path, "[Shortcuts]\nToggleSneak=Y\nZoom=2\n");
    var reassigned = ToolkitSettings.Load(path);
    Check(reassigned.Validate() && Find(reassigned.ShortcutsFields, "TabList").Value == "TAB" &&
          Find(reassigned.ShortcutsFields, "ClientMenu").Value == "6", "implicit shortcuts respect saved keys");
    File.WriteAllText(path, "[TabList]\nBlurStrength=9\n");
    Check(!ToolkitSettings.Load(path).Validate(), "Tab List rejects excessive blur");
    File.WriteAllText(path, "[TabList]\nRowsPerColumn=9\n");
    Check(!ToolkitSettings.Load(path).Validate(), "Tab List cannot exceed eight rows");
    File.WriteAllText(path, "[TabList]\nRowsPerColumn=1\nScale=200\nAvatarSize=64\nShowAvatars=false\n");
    Check(ToolkitSettings.Load(path).Validate(), "Tab List accepts customization limits");
    File.WriteAllText(path, "[ToggleSneak]\nCustom=obsolete\n[Shortcuts]\nZoom=V\n");
    var legacyShortcuts = ToolkitSettings.Load(path);
    Check(legacyShortcuts.Validate() && Find(legacyShortcuts.ShortcutsFields, "ToggleSneak").Value == "B",
        "obsolete mode is ignored and legacy shortcuts reserve a free Custom Key");
    Find(legacyShortcuts.ShortcutsFields, "ToggleSneak").Value = "v";
    Check(!legacyShortcuts.Validate(), "Custom Key conflicts are rejected");
    File.WriteAllText(path, "[Shortcuts]\nZoom=6\nSafeDetach=2\n");
    Check(Find(ToolkitSettings.Load(path).ShortcutsFields, "ClientMenu").Value == "K",
          "legacy implicit menu binding does not steal an existing 6");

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
    zoomKey.Value = "2";
    var menu = Find(settings.ShortcutsFields, "ClientMenu");
    Check(menu.Value == "2" && !settings.Validate() && menu.Error.Length > 0, "2 conflicts with the default menu key");
    menu.Value = "J";
    Check(settings.Validate(), "2 can be used after rebinding Client Menu");
    menu.Value = "2";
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
    File.WriteAllText(path, "[Zoom]\nFov=0.5\nThirdPersonFov=140\nZoomOutDurationMs=137\n");
    settings = ToolkitSettings.Load(path);
    Check(settings.Validate() && Find(settings.ZoomFields, "FirstPersonFov").Value == "5" &&
          Find(settings.ZoomFields, "ThirdPersonFov").Value == "107.4" &&
          Find(settings.ZoomFields, "EaseOut").Checked == true && Find(settings.ZoomFields, "ShowCurrentFov").Checked == false,
          "legacy FOV presets are limited to the camera range without invalidating the launcher");
    Find(settings.ZoomFields, "ShowCurrentFov").Value = "true";
    settings = settings.Save();
    Check(Find(settings.ZoomFields, "ShowCurrentFov").Checked == true &&
          Find(settings.ZoomFields, "ZoomOutDurationMs").Value == "14" && File.ReadAllText(path).Contains("ZoomOutDurationMs=137") &&
          File.ReadAllText(path).Contains("Fov=0.5"),
          "saving the HUD setting preserves exact milliseconds and unrelated legacy keys");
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
        Find(settings.ZoomFields, "ZoomInDurationMs").Value == "13" &&
        Find(settings.ZoomFields, "ZoomOutDurationMs").Value == "50", "legacy settings preserve units within the new ranges");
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
    ModuleStartup.ConfirmStart(1, () => true);
    var rejectedBuild = StartupRejection(4);
    Check(rejectedBuild.Message.Contains("rejected this Minecraft build") &&
        !rejectedBuild.Message.Contains("logs") && StartupRejection(0).Message.Contains("start the toolkit worker"),
        "build validation and worker creation are distinct failures before feature logs exist");
    foreach (var result in new uint[] { 1, 2, 3, 99 })
        Check(StartupRejection(result).Message.Contains("did not confirm startup"),
            "unconfirmed startup is never reported as a build rejection");
    Check(StartupRejection(1).Message.Contains("DirectComposition"),
        "an unconfirmed worker points to the required menu compositor");
    foreach (var failure in new Exception[] { rejectedBuild, StartupRejection(1), new FileNotFoundException("Missing module"),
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

static async Task TestGameWindowWait()
{
    GameProcess closing = new(1, 0), starting = new(2, 0), replacement = new(3, 300);
    var activations = new List<int>();
    var elapsed = TimeSpan.Zero;
    Task<GameProcess> Wait(Func<int, GameProcess[]> snapshot, CancellationToken token = default)
    {
        var poll = 0;
        elapsed = TimeSpan.Zero;
        activations.Clear();
        return GameWindowWait.WaitAsync(() => snapshot(++poll), () =>
        {
            activations.Add(poll);
            return starting.Id;
        }, _ => { }, token, () => elapsed, (interval, cancellation) =>
        {
            cancellation.ThrowIfCancellationRequested();
            elapsed += interval;
            return Task.CompletedTask;
        });
    }

    var game = await Wait(poll => poll switch
    {
        1 or 2 => [closing],
        3 or 4 => [],
        5 => [starting],
        6 => [],
        _ => [replacement]
    });
    Check(game == replacement && activations.SequenceEqual([3]),
        "overlapping restart activates once after the closing process exits and accepts its replacement");
    game = await Wait(poll => poll switch { 1 or 3 or 4 => [], 2 => [starting], _ => [replacement] });
    Check(game == replacement && activations.SequenceEqual([1]),
        "cold start never reactivates during a gap between the initial process and the game window");
    game = await Wait(poll => poll == 1 ? [starting] : [starting, replacement]);
    Check(game == replacement && activations.Count == 0,
        "a running session can open a single window without another activation");
    game = await Wait(_ => [replacement]);
    Check(game == replacement && activations.Count == 0, "reuse an existing window immediately");
    try
    {
        await Wait(_ => [replacement, new GameProcess(4, 400)]);
        throw new Exception("multiple Minecraft windows accepted");
    }
    catch (InvalidOperationException ex) when (ex.Message.Contains("More than one"))
    {
        Check(activations.Count == 0, "ambiguous windows never activate another instance");
    }

    using var cancel = new CancellationTokenSource();
    try
    {
        await Wait(poll =>
        {
            if (poll == 1) return [closing];
            cancel.Cancel();
            return [];
        }, cancel.Token);
        throw new Exception("cancelled restart continued");
    }
    catch (OperationCanceledException ex) when (ex.CancellationToken == cancel.Token)
    {
        Check(activations.Count == 0, "cancellation during the final process check prevents activation");
    }
    try
    {
        await Wait(poll => poll < 359 ? [closing] : []);
        throw new Exception("missing game window did not time out");
    }
    catch (TimeoutException)
    {
        Check(elapsed == TimeSpan.FromSeconds(90) && activations.SequenceEqual([359]),
            "late activation and process replacement share the original 90-second deadline");
    }
}

static async Task TestNoticePresentation()
{
    var failure = new InvalidOperationException("Unsupported package");
    foreach (var (frames, rendered, expectDialog) in new (double[] Frames, bool Rendered, bool ExpectDialog)[]
    {
        ([], false, true),                    // No rendering ticks.
        ([0, .000042], true, true),          // Stall at the leading edge.
        ([0, .5, 0], true, true),            // Only part of the word appeared.
        ([0, 0], true, true),                // Jump directly to the endpoint.
        ([0, 1], false, true),               // A readable frame was only scheduled.
        ([0, 1, .65], true, false),             // Stall after the label became visible.
        ([0, .7, 1, .25, 0], true, false)    // Ordinary dismissal.
    })
    {
        var log = new List<string>();
        var dialogs = new List<string>();
        var presentation = new NoticePresentation();
        await StartupFailure.ReportAsync(failure, message => { log.Add(message); return true; }, () =>
        {
            foreach (var progress in frames)
            {
                var frame = NoticeLayout.At(0, 0, 1280, 720, 1 / 1.5, 1 / 1.5, progress, 3.9);
                presentation.Observe(frame, confirm => { if (rendered) confirm(); });
            }
            presentation.RequireShown();
            return Task.CompletedTask;
        }, dialogs.Add);
        Check(log[0].Contains(failure.Message) && (expectDialog
            ? log.Count == 2 && log[1].Contains("readable frame") && dialogs.SequenceEqual([failure.Message])
            : log.Count == 1 && dialogs.Count == 0),
            $"only an unseen ERROR needs the original dialog, frames [{string.Join(", ", frames)}], rendered {rendered}");
    }
}

static InvalidOperationException StartupRejection(uint result)
{
    try
    {
        ModuleStartup.ConfirmStart(result, () => result == 1 ? false : throw new Exception("unexpected worker check"));
        throw new Exception("unconfirmed startup accepted");
    }
    catch (InvalidOperationException failure) { return failure; }
}

static void TestFreshStartup()
{
    var image = new ModuleStartup.Image("toolkit/GameMod.dll", 4096, 1024);
    var reads = 0;
    var observed = ModuleStartup.WaitForImage(() => ++reads == 1
        ? throw new System.ComponentModel.Win32Exception() : image, TimeSpan.FromSeconds(1));
    Check(observed == image && reads == 2, "a transient first inspection can recover within its deadline");
    reads = 0;
    try
    {
        ModuleStartup.WaitForImage(() =>
        {
            ++reads;
            throw new InvalidOperationException("different module path");
        }, TimeSpan.FromSeconds(1));
        throw new Exception("explicit mismatch was ignored");
    }
    catch (InvalidOperationException) { }
    Check(reads == 1, "an explicit path mismatch is never retried");
    try
    {
        ModuleStartup.WaitForImage(() => null, TimeSpan.FromMilliseconds(50));
        throw new Exception("missing proof of ownership was accepted");
    }
    catch (TimeoutException) { }
    var loaded = true;
    var released = 0;
    var messages = new List<string>();
    bool Release(nint address)
    {
        Check(loaded && address == image.Address, "only the fresh load can be released");
        ++released;
        loaded = false;
        return true;
    }

    uint Start(Func<nint, uint> schedule, Func<ModuleStartup.Image?>? inspect = null,
        Func<nint, bool>? releaseLoad = null, Func<nint>? resolve = null, uint receipt = 4096,
        string? path = null) =>
        ModuleStartup.StartFresh(image, path ?? image.Path, receipt, inspect ?? (() => loaded ? image : null),
            resolve ?? (() => image.Address + 32), schedule, releaseLoad ?? Release, messages.Add);

    static uint Rejected(nint entry) => throw new ModuleStartup.NotScheduled(5);
    try { Start(Rejected); throw new Exception("scheduling failure was lost"); }
    catch (ModuleStartup.NotScheduled) { }
    Check(released == 1 && ModuleStartup.NeedsStart(() => loaded, () => false,
        CancellationToken.None, TimeSpan.FromSeconds(1)), "a known unused load allows a fresh retry");
    loaded = true;
    Check(Start(_ => 1) == 1 && released == 1, "corrected launch starts once and keeps its module");
    try { Start(Rejected, resolve: () => throw new IOException("transient lookup failure")); }
    catch (IOException) { }
    Check(released == 2, "an entry lookup failure before scheduling releases the verified unused load");
    loaded = true;
    foreach (var other in new ModuleStartup.Image?[]
             { null, image with { Address = 8192 }, image with { Size = 512 }, image with { Path = "other/GameMod.dll" } })
    {
        var checks = 0;
        try { Start(Rejected, () => ++checks == 1 ? image : other); }
        catch (ModuleStartup.NotScheduled) { }
        Check(checks == 2 && released == 2, "lost ownership or a changed image prevents cleanup");
    }
    foreach (var mismatch in new[] { "path", "receipt", "entry", "session" })
    {
        try
        {
            Start(_ => throw new Exception("unverified dispatch"),
                () => mismatch == "session" ? null : image,
                resolve: () => mismatch == "entry" ? 8192 : 4128,
                receipt: mismatch == "receipt" ? 8192u : 4096u, path: mismatch == "path" ? "other.dll" : image.Path);
            throw new Exception("expected rejection");
        }
        catch (InvalidOperationException) { }
    }
    foreach (var failure in new Exception[] { new TimeoutException(), new InvalidOperationException(),
        new System.ComponentModel.Win32Exception() })
    {
        try { Start(_ => throw failure); }
        catch (Exception ex) when (ReferenceEquals(ex, failure)) { }
    }
    Check(Start(_ => 0) == 0 && Start(_ => 4) == 4 && released == 2,
        "an uncertain or completed startup never gets launcher cleanup");

    foreach (var same in new[] { false, true })
    {
        reads = 0;
        try
        {
            Start(_ => throw new Exception("verification did not finish"), () =>
                ++reads == 1 ? throw new IOException("transient inspection") : same ? image : null);
            throw new Exception("inspection failure was lost");
        }
        catch (IOException) { }
        Check(reads == 2 && released == (same ? 3 : 2),
            "cleanup after a verification error requires a fresh, conclusive ownership check");
        loaded = true;
    }

    foreach (var timeout in new[] { false, true })
    {
        var attempts = 0;
        messages.Clear();
        try
        {
            Start(Rejected, releaseLoad: _ =>
            {
                ++attempts;
                if (timeout) throw new TimeoutException();
                return false;
            });
            throw new Exception("expected scheduling failure");
        }
        catch (ModuleStartup.NotScheduled) { }
        Check(attempts == 1 && messages.Count == 1, "failed cleanup is logged once and preserves the original error");
    }
}

static void Check(bool condition, string description)
{
    if (!condition)
        throw new InvalidOperationException(description);
}
