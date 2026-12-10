// SPDX-License-Identifier: MIT
using System.Runtime.InteropServices;
using Kiln;

namespace BigCan;

/// <summary>What bigcan:water carries: a can's water in units (charges x 64, as the game counts it) and its maximum.</summary>
[StructLayout(LayoutKind.Sequential, Pack = 1)]
public struct Water
{
    public uint Units;
    public uint Max;
}

/// <summary>
/// Sidecar sample (docs/kiln/services/replication.md "Sidecars"): a Big Watering Can of this mod's own (an item block of
/// kind watering-can, <c>Holds = 2000</c> with <c>LargeHolds</c>) holds 2,000 charges. The server
/// keeps the real water, but the game sends players a container's water as two 16-bit numbers, which stop at 1,023
/// charges (65,535 units): above that every player's game would show a full can. So the server also sends Kiln clients
/// that have this mod the true value on Kiln's own channel (a replicated extension, bigcan:water@1), and the can's detail
/// view shows it (Ui.Values.InstanceItemBar, where the client has it). The value is keyed by the can's server entity, which
/// Kiln tells only a provider that asks for the exact item (the instance opt-in, for a can in the player's own inventory or
/// the open container); a slot bar is never told which can it draws, so the slots keep the game's bar (full above 1,023
/// charges). The value only travels while a can holds more than 1,023 charges: below that
/// the game's own number is exact, and the value is cleared. A player without the mod (or without Kiln) never gets a
/// frame; their can shows full until it is down to 1,023 charges (a per-peer filter can show them a fraction instead:
/// Replication.Filter).
/// </summary>
public sealed class BigCanMod : Mod
{
    private const string GameCan = "Tool_T1_WateringCan", BigCanName = "bigcan.big-can";
    private const int Charges = 2000, Exact = 1023;
    private static readonly UiText Label = UiText.Of(("en", "Charges"), ("de", "Ladungen"));
    private ReplicatedExtension<Water>? _water;
    private ItemId _can;

    public override void OnLoad()
    {
        // both sides, in OnLoad: Kiln advertises it in the join handshake and opens its channel before anyone joins
        _water = Replication.Extension<Water>("bigcan:water", 1);
        // the can itself: a typed item block (Kiln names only); players without this mod see the game's own can in its place
        Blocks.Define("big-can", new ItemBlock
        {
            Name = "Big Watering Can",
            Description = "Holds 2,000 charges of water. Players without Kiln see the game's watering can, shown full until it is down to 1,023.",
            Kind = ItemKind.WateringCan,
            Holds = Charges,
            LargeHolds = true,
            VanillaLook = GameCan,
        });
        // the server: the can holds 2,000 charges (cans made from now on), and its water travels while it holds more than 1,023
        if (Mods.Side == ModSide.Server || Capabilities.Is("repl.sidecar"))
        {
            try
            {
                _water.On<Ecs.Fuel>(Provide);
            }
            catch (KilnUnavailableException e)
            {
                Log.Warn($"bigcan: {e.Message}: Kiln clients see the game's 16-bit water");
            }
        }
        // the client: the can's detail number and bar from the true value. Detail reads the can's own value (keyed by its
        // server entity), so it is an instance provider: a plain ItemBar is told the item's type only
        _can = Items.Lookup(BigCanName)?.Id ?? default;
        Try(Ui.Values.DetailCapability, () => Ui.Values.InstanceItemBar(_can, Detail));
        _water.Changed += e => Log.Debug($"bigcan: can {e.Entity}: {(e.Value is { } v ? $"{v.Units / 64}/{v.Max / 64} charges" : "the game's own value")}");
    }

    // tick thread, once per step for each can a Kiln client with the mod was sent
    private static bool Provide(EntityId can, ref Water value)
    {
        if (Items.Fuel.Read(can) is not { } f || f.Units <= Exact * Items.Fuel.UnitsPerCharge) return false;  // exact on the wire: no value
        value = new Water { Units = (uint)f.Units, Max = (uint)f.Max };
        return true;
    }

    // ServerEntity is None for a can Kiln cannot prove (another player's, the first frame of a new screen): the game's number stays
    private UiProviderDecision Detail(in UiValueContext context, in UiItemView item, UiBarValue accumulated)
    {
        if (_water is null || item.ServerEntity.IsNone || !_water.TryGet(item.ServerEntity, out var w) || w.Max == 0)
            return UiProviderDecision.Pass;
        return UiProviderDecision.Replace(new UiBarEdit(Fraction: Math.Clamp((float)w.Units / w.Max, 0f, 1f), Current: w.Units / 64,
            Max: w.Max / 64, Label: new UiLabelEdit(UiLabelMode.Set, Label)));
    }

    private void Try(string capability, Func<UiValueRegistration> register)
    {
        try
        {
            var r = register();
            if (!r.Ok) Log.Info($"bigcan: {capability} refused: {r.Reason}");
        }
        catch (KilnUnavailableException e)
        {
            Log.Info($"bigcan: {e.Message} (the HUD keeps the game's number)");
        }
    }
}
