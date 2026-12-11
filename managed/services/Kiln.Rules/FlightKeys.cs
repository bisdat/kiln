// SPDX-License-Identifier: MIT
// Character flight's flight key (game client; since 0.2.0-dev.32.37, asked for by a controller player on 12-10). The
// player picks how character flight takes off in Settings > Kiln > Character flight (flight-client.json; the creative
// menu's Character flight panel shows the same pick as chips):
//  - Jump (the default): airborne, the character takes off, as before;
//  - Flight key: Kiln's flight key turns flight on and off, so a jump stays a jump while it is off. While it is on, the
//    character walks, runs and sprints on the ground and takes off as soon as it leaves the ground; Kiln's up and down
//    keys (controller Y and B by default, rebindable on Kiln's Keys page) climb and sink.
// The pick and the key's state go to the server over kiln:rules (RulesNet message 4); the server's rules decide whether
// there is a flight at all and send KILN_RULES_FLIGHT_KEY / FLIGHT_ON to both worlds (RulesRuntime.WithFlightKey). Up and
// down press the game's own Jump and Sneak in this game's input (kiln.client.game_input), so they reach the server in the
// replicated input like a held key: no extra message per press, nothing the server has to trust.
namespace Kiln;

/// <summary>Kiln's config "flight" (client): kiln/config/flight-client.json.</summary>
[Comment("Character flight in this game (when a server or creative mode lets your character fly).")]
internal sealed class FlightSettings
{
    [Comment("How character flight takes off. Jump: a jump (or a step off a ledge) starts the flight, as before. FlightKey: " +
             "Kiln's flight key turns flight on and off, so a jump stays a jump; while it is on you walk and sprint on the " +
             "ground and fly as soon as you leave it, and the up and down keys (controller Y and B by default; Kiln menu > " +
             "Keys) climb and sink. A server's own rule may choose for you.")]
    public CharacterFlightTakeoff Takeoff { get; set; } = CharacterFlightTakeoff.Jump;
}

internal static class FlightKeys
{
    public const string ToggleId = "kiln.flight.toggle", UpId = "kiln.flight.up", DownId = "kiln.flight.down";
    public const string ToggleDefault = "Pad:RB+LS", UpDefault = "Pad:Y", DownDefault = "Pad:B";
    internal const string ConfigName = "flight";

    private static readonly object Lock = new();
    private static ModConfig<FlightSettings>? _config;
    private static KeyBinding? _toggle, _upKey, _downKey;
    private static IDisposable? _sample;
    private static bool _started, _sampleTried;
    private static volatile bool _on, _up, _down, _steer;

    /// <summary>The player's pick (Jump until the config is read).</summary>
    public static CharacterFlightTakeoff Takeoff => _config?.Value.Takeoff is { } t && Enum.IsDefined(t) ? t : CharacterFlightTakeoff.Jump;

    /// <summary>The creative menu's chips: the pick changed. False when the config is not there (no UI, a server).</summary>
    public static bool SetTakeoff(CharacterFlightTakeoff takeoff)
    {
        if (_config is not { } c || !Enum.IsDefined(takeoff)) return false;
        if (c.Value.Takeoff == takeoff) return true;
        c.Value.Takeoff = takeoff;
        c.Save();
        if (takeoff != CharacterFlightTakeoff.FlightKey) _on = false;
        return true;
    }

    /// <summary>Game client only: the config, the three keys and the client tick.</summary>
    public static void Start()
    {
        lock (Lock)
        {
            if (_started) return;
            _started = true;
        }
        try
        {
            if (!Client.IsClient || !Ui.Available) return;
        }
        catch (Exception e) when (e is FileNotFoundException or FileLoadException or TypeLoadException)
        {
            return;  // no Kiln.Ui (a dedicated server's host folder)
        }
        var outer = ModContext.CurrentMod;
        ModContext.CurrentMod = null;  // Kiln's, not the mod whose tick happened to start it
        try
        {
            _config = Config.Find(ConfigName + "-client") as ModConfig<FlightSettings> ??
                      Config.Register<FlightSettings>(ConfigKind.Client, ConfigName);
            var category = KilnText.T("flight.key.category");
            _toggle = KeyBindings.Register(ToggleId, ToggleDefault, Toggle, KilnText.T("flight.key.toggle"), category);
            _upKey = KeyBindings.Register(UpId, UpDefault, null, KilnText.T("flight.key.up"), category);
            _downKey = KeyBindings.Register(DownId, DownDefault, null, KilnText.T("flight.key.down"), category);
            _upKey.OnPress = () => _up = true;
            _upKey.OnRelease = () => _up = false;
            _downKey.OnPress = () => _down = true;
            _downKey.OnRelease = () => _down = false;
            _upKey.Enabled = _downKey.Enabled = false;  // only while the flight key has flight on: the buttons are the game's otherwise
            KilnText.Changed += Relabel;
            Client.Tick += Tick;
            RulesRuntime.Log(LogLevel.Info, $"character flight: take-off by {Takeoff} (Settings > Kiln > Character flight); flight key " +
                                            $"{_toggle.Key}, up {_upKey.Key}, down {_downKey.Key}");
        }
        catch (Exception e)
        {
            RulesRuntime.Log(LogLevel.Warn, $"character flight's flight key unavailable: {e.Message}");
        }
        finally
        {
            ModContext.CurrentMod = outer;
        }
    }

    private static void Relabel()
    {
        try
        {
            var category = KilnText.T("flight.key.category");
            foreach (var (b, key) in new[] { (_toggle, "flight.key.toggle"), (_upKey, "flight.key.up"), (_downKey, "flight.key.down") })
                if (b is not null)
                {
                    b.Description = KilnText.T(key);
                    b.Category = category;
                }
        }
        catch (Exception)
        {
            // no UI
        }
    }

    /// <summary>What a press of the flight key does: the next state of the key, and the text to show (a KilnText key),
    /// from the player's pick and the rules this game applies now (<paramref name="flags"/>: KILN_RULES_* of
    /// RulesNet.Local).</summary>
    internal static (bool On, string Toast) Toggle(bool on, CharacterFlightTakeoff pick, uint flags)
    {
        if (pick != CharacterFlightTakeoff.FlightKey) return (false, "flight.toast.pick");
        if ((flags & RulesNative.CharacterFlight) == 0) return (false, "flight.toast.no_flight");
        if ((flags & RulesNative.FlightKey) == 0) return (on, "flight.toast.jump_here");
        return on ? (false, "flight.toast.off") : (true, "flight.toast.on");
    }

    /// <summary>Whether the up and down keys steer now: the server's rules for this game say the flight key has flight on.</summary>
    internal static bool Steers(uint flags) =>
        (flags & (RulesNative.CharacterFlight | RulesNative.FlightKey | RulesNative.FlightOn)) ==
        (RulesNative.CharacterFlight | RulesNative.FlightKey | RulesNative.FlightOn);

    /// <summary>What a sample presses: up is the game's Jump (climb, and a take-off from the ground), down its Sneak (sink,
    /// and the landing), only while the keys steer.</summary>
    internal static (bool Jump, bool Sneak) Presses(bool steers, bool up, bool down) => (steers && up, steers && down);

    /// <summary>The key's state after the rules changed: when flight leaves the rules (turned off, a building area left,
    /// another server) or the pick is no longer the flight key, the key is off again, so flight never starts by itself
    /// later. (The key only turns on while the rules carry flight: <see cref="Toggle(bool, CharacterFlightTakeoff, uint)"/>.)</summary>
    internal static bool Keep(bool on, CharacterFlightTakeoff pick, uint flags) =>
        on && pick == CharacterFlightTakeoff.FlightKey && (flags & RulesNative.CharacterFlight) != 0;

    private static void Toggle()
    {
        var (on, toast) = Toggle(_on, Takeoff, RulesNet.Local.Flags);
        _on = on;
        RulesNet.SetLocalInput(new(Takeoff, _on));
        var key = _upKey?.Key.ToString() ?? UpDefault;
        var down = _downKey?.Key.ToString() ?? DownDefault;
        try
        {
            Hud.Toast(KilnText.T(toast, ("up", key), ("down", down)), toast is "flight.toast.on" or "flight.toast.off" ? ToastKind.Info : ToastKind.Warning, 3);
        }
        catch (Exception)
        {
            // no HUD: kiln.log has the rules line
        }
    }

    // The client's tick: the keys follow the rules this game applies, and the pick and key go to the server when they change.
    private static void Tick(in TickInfo _)
    {
        try
        {
            var flags = RulesNet.Local.Flags;
            var pick = Takeoff;
            if (_on && !Keep(_on, pick, flags)) _on = false;
            var steers = Steers(flags) && _on;
            if (steers != _steer)
            {
                _steer = steers;
                if (_upKey is not null) _upKey.Enabled = steers;
                if (_downKey is not null) _downKey.Enabled = steers;
                if (!steers) _up = _down = false;  // a held button's release no longer reaches a disabled key
                if (steers) EnsureSample();
            }
            RulesNet.SetLocalInput(new(pick, _on && pick == CharacterFlightTakeoff.FlightKey));
        }
        catch (Exception)
        {
            // no rules channel yet
        }
    }

    // Game input is hooked at its first use: only once someone flies with the flight key.
    private static void EnsureSample()
    {
        if (_sampleTried) return;
        _sampleTried = true;
        _sample = GameInput.ServiceOnSample("kiln.rules.flight-keys", static (ref GameInputSample s) =>
        {
            var (jump, sneak) = Presses(_steer, _up, _down);
            if (jump) s.Press(GameAction.Jump);
            if (sneak) s.Press(GameAction.Sneak);
        }, out var why);
        RulesRuntime.Log(_sample is null ? LogLevel.Warn : LogLevel.Info, _sample is null
            ? $"character flight: the up and down keys cannot press the game's jump and sneak here ({why}); jump and sneak still climb and sink"
            : "character flight: the up and down keys press the game's jump and sneak (kiln.client.game_input)");
    }
}
