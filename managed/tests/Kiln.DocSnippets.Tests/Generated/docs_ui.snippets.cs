// Made by tools/docs-site/snippets.py from docs/kiln/ui.md: do not edit; edit the page or
// tools/docs-site/snippets.json and run python3 -I tools/docs-site/snippets.py
#pragma warning disable CS1591

namespace DocSnippets.docs_ui_15
{
    using static DocSnippets.docs_ui_15.Stubs;
    internal static class Stubs
    {
        public static void Preview(Color c) { }
    }
    public sealed partial class Snippet : Mod
    {
#line 1089 "docs/kiln/ui.md"
private Color _cloak = new(176, 32, 32);
private static readonly Color[] Dyes = [new(176, 32, 32), new(32, 96, 176), new(212, 175, 55), new(40, 40, 40)];

public override void OnLoad() => Ui.Window("Cloak colour", ui =>
{
    ui.Text("Cloak");
    if (ui.ColorPicker("cloak", ref _cloak, Dyes)) Client.Post(() => Preview(_cloak));   // true in the frames it changed
});
#line default
    }
}

namespace DocSnippets.docs_ui_28
{
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 1761 "docs/kiln/ui.md"
// a short thump on the controller the player is using, fading out
PadRumble.Play(PadRumble.ActiveController, low: 0.8f, high: 0.3f, TimeSpan.FromMilliseconds(250), fade: true);

// a hum until it is stopped
RumbleHandle hum = PadRumble.Play(0, low: 0.2f, high: 0f, TimeSpan.Zero);
PadRumble.Stop(hum);
PadRumble.StopAll();                              // every effect this mod plays

PadRumbleState m = PadRumble.State(0);           // the motors as Kiln last set them
#line default
        }
    }
}

namespace DocSnippets.docs_ui_29
{
    using static DocSnippets.docs_ui_29.Stubs;
    internal static class Stubs
    {
        public static void OnWandKey(KeyPress p) { }
        public static void Resize(int by) { }
        public static void PutAway(ToolInputEnd why) { }
        public static void Warn(string? why) { }
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 1813 "docs/kiln/ui.md"
if (!ToolInput.Available) return;
var session = ToolInput.Begin(new ToolInputOptions
{
    Keys = [0x52, 0x09, 0x0D, 0x2E, 0x51],               // R, Tab, Enter, Delete, Q: with any modifiers
    Chords = [new KeyChord(0x5A, KeyMods.Ctrl)],          // Ctrl+Z only (Z alone stays the game's)
    Wheel = true,                                         // the wheel's notches: OnWheel
    Hotbar = ToolInput.HotbarAvailable,                   // the hotbar keeps its slot, whatever the binding
    Pointer = true,                                       // left and right buttons over the game's view: OnKey
    HoldActions = [GameAction.PrimaryAttack, GameAction.SecondaryAttack],  // no swing, no bow draw
    OnKey = p => OnWandKey(p),                            // press, repeats, release (p.Owned), p.Position for buttons
    OnWheel = w => Resize(w.Delta * (w.Mods.HasFlag(KeyMods.Shift) ? 10 : 1)),
    OnEnd = why => PutAway(why),                          // Closed, GameMenu, Death, World (not at an unload)
});
if (!session.Ok) Warn(session.Reason);
// ... session.Dispose() when the tool is put away
#line default
        }
    }
}

namespace DocSnippets.docs_ui_33
{
    using static DocSnippets.docs_ui_33.Stubs;
    internal static class Stubs
    {
        public static void BurnLetter() { }
        public static void AskInKilnsOwnWindow(string? why) { }
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 2792 "docs/kiln/ui.md"
using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(30));
try
{
    if (await Ui.Confirm("Burn the letter?", "It is gone for good.", "Burn", "Keep", timeout.Token))
        Client.Post(BurnLetter);
}
catch (OperationCanceledException)
{
    // no answer in 30 seconds: the question is off the screen
}
catch (KilnUnavailableException e)
{
    AskInKilnsOwnWindow(e.Reason);  // another game build, a dedicated server, ...
}
#line default
        }
    }
}

namespace DocSnippets.docs_ui_34
{
    using static DocSnippets.docs_ui_34.Stubs;
    internal static class Stubs
    {
        public static EntityId villager => default!;
        public static void TellPlayer(string? text) { }
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 2865 "docs/kiln/ui.md"
try
{
    var result = await Ui.OpenEntityScreen(villager, EntityScreenKind.NpcCrafting);
    if (!result.Opened)
        TellPlayer(result.Reason);  // TargetGone: not in this client's world; NoWorkshop: not a crafter; ...
}
catch (KilnUnavailableException e)
{
    TellPlayer(e.Reason);  // a dedicated server, another game build, ...
}
#line default
        }
    }
}

namespace DocSnippets.docs_ui_35
{
    using static DocSnippets.docs_ui_35.Stubs;
    internal static class Stubs
    {
        public static EntityId[] CraftingSurvivors() => System.Array.Empty<EntityId>();
        public static string SurvivorName(EntityId survivor) => "";
        public static void TellPlayer(string? text) { }
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 3101 "docs/kiln/ui.md"
// One entry per survivor; picking one shows that survivor's crafting screen, in the same session.
EntityId[] survivors = CraftingSurvivors();   // the mod's own list: 1 to 10
var entries = survivors.Select(s => new EntityScreenNavEntry(SurvivorName(s))).ToArray();  // a string or a UiText.Of(...)

if (!Ui.EntityScreenNavAvailable)
{
    TellPlayer(Ui.EntityScreenNavUnavailableReason);  // a dedicated server, another game build, ...
    return;
}
var result = await Ui.OpenEntityScreenSession(survivors[0], EntityScreenKind.NpcCrafting, entries, selected: 0);
if (!result.Ok)
{
    TellPlayer(result.Reason);  // TargetGone, NoWorkshop, Busy (another session is open), ...
    return;
}
var session = result.Session!;
session.SelectionChanged += s => _ = ShowSurvivor(s, survivors[s.Selected]);
session.Ended += s => Log.Info($"{s.DisplayName}: {s.EndReason}");  // Closed: the player's back, death, a teleport, ...

async Task ShowSurvivor(EntityScreenSession s, EntityId survivor)
{
    try
    {
        var open = await s.SwitchTo(survivor, EntityScreenKind.NpcCrafting);
        if (!open.Opened)
            TellPlayer(open.Reason);  // the session stays on the screen the game shows
    }
    catch (InvalidOperationException)
    {
        // the session ended meanwhile
    }
}
#line default
        }
    }
}
