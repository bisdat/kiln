// SPDX-License-Identifier: MIT
// Kiln's item ids (kiln#247): the mod's face. The store is InstanceStore.Uid.cs; how an id finds its item again is
// InstanceData's (docs/kiln/modding/inventory.md "An item's own id", docs/kiln/services/saves.md "Kiln's item ids").
using System.Diagnostics.CodeAnalysis;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace Kiln;

/// <summary>Kiln's id of one particular item: a random 128-bit value (a version 4 <see cref="Guid"/>) Kiln draws on the
/// server the first time a mod asks for the item's id (<see cref="ItemInstanceDataExtensions.GetUid"/>), and keeps with the
/// item through moves, saves, restarts, rejoins and <c>kill -9</c>, by the same rules as <see cref="InstanceData"/>. Two
/// items never carry the same id. Key your own data by it (a <see cref="WorldData"/> dictionary: it is written as its text,
/// also as a dictionary key) and go back to the item with <see cref="InstanceData.FindUid"/>. Like
/// <see cref="ItemId"/>, it names an item rather than being one: the item's name is the item's
/// (<c>Items.Get(item.Item).DisplayName</c>). <c>default</c> is <see cref="None"/>. Since 0.2.0-dev.32.35.</summary>
/// <param name="Value">The id; <see cref="Guid.Empty"/> is <see cref="None"/>.</param>
[JsonConverter(typeof(ItemUidJsonConverter))]
public readonly record struct ItemUid(Guid Value)
{
    /// <summary>No id (the default value).</summary>
    public static ItemUid None => default;

    /// <summary>True for <see cref="None"/>.</summary>
    public bool IsNone => Value == Guid.Empty;

    /// <summary>The id as 36 characters (<c>"0f8fad5b-d9cb-469f-a165-70867728950e"</c>), <c>"none"</c> for <see cref="None"/>.</summary>
    public override string ToString() => IsNone ? "none" : Value.ToString("D");

    /// <summary>Reads <see cref="ToString"/> back: a GUID in any of the forms <see cref="Guid.TryParse(string?, out Guid)"/>
    /// reads (<see cref="None"/> for <c>"none"</c> or the empty GUID). False, and <see cref="None"/>, for anything else.</summary>
    /// <param name="text">The text.</param>
    /// <param name="uid">The id read.</param>
    public static bool TryParse([NotNullWhen(true)] string? text, out ItemUid uid)
    {
        uid = None;
        if (text is null) return false;
        if (string.Equals(text.Trim(), "none", StringComparison.OrdinalIgnoreCase)) return true;
        if (!Guid.TryParse(text, out var g)) return false;
        uid = new ItemUid(g);
        return true;
    }
}

/// <summary>An <see cref="ItemUid"/> in JSON: its text (a JSON string), also as a dictionary key.</summary>
internal sealed class ItemUidJsonConverter : JsonConverter<ItemUid>
{
    public override ItemUid Read(ref Utf8JsonReader reader, Type typeToConvert, JsonSerializerOptions options) =>
        reader.TokenType == JsonTokenType.String ? Parse(reader.GetString()) : throw new JsonException("an item id is a JSON string");

    public override void Write(Utf8JsonWriter writer, ItemUid value, JsonSerializerOptions options) => writer.WriteStringValue(value.Value.ToString("D"));

    public override ItemUid ReadAsPropertyName(ref Utf8JsonReader reader, Type typeToConvert, JsonSerializerOptions options) => Parse(reader.GetString());

    public override void WriteAsPropertyName(Utf8JsonWriter writer, ItemUid value, JsonSerializerOptions options) =>
        writer.WritePropertyName(value.Value.ToString("D"));

    private static ItemUid Parse(string? text) =>
        ItemUid.TryParse(text, out var uid) ? uid : throw new JsonException($"'{text}' is not an item id");
}

public static partial class InstanceData
{
    /// <summary>What the item id calls throw on a game client that runs no world of its own (a joined game, the menu).</summary>
    internal const string UidClientReason = "item ids are the server's: a game client in another's world has none " +
                                            "(the mod's server side can send it a value of its own keyed by the item, InstanceSync)";

    /// <summary>Tests: this process counts as a game client that runs no world of its own. Null: asked of
    /// <see cref="Mods.Side"/> and <see cref="Lifecycle.Phase"/>.</summary>
    internal static Func<bool>? JoinedClientOverride;

    private static bool JoinedClient => JoinedClientOverride?.Invoke() ?? (Mods.Side == ModSide.Client && Lifecycle.Phase == ServerPhase.Idle);

    /// <summary>The item that carries <paramref name="uid"/> now, in this session; null when no item does: its item was
    /// destroyed, waits for its holder or its player (<see cref="ItemUidParkedEvent"/>), was set aside
    /// (<see cref="ItemUidLostEvent"/>, <see cref="InstanceLossReason.Ambiguous"/>), was not matched yet after this load
    /// (<see cref="ItemUidRestoredEvent"/> says when it is), or the id was never Kiln's. A plain lookup: it never assigns,
    /// moves or reads the game. Since 0.2.0-dev.32.35.</summary>
    /// <param name="uid">The id.</param>
    /// <exception cref="ArgumentException"><paramref name="uid"/> is <see cref="ItemUid.None"/>.</exception>
    /// <exception cref="KilnUnavailableException"><c>saves.instance_data</c> is off, or a game client that runs no world of its
    /// own (item ids are the server's).</exception>
    /// <exception cref="InvalidOperationException">Not on the tick thread.</exception>
    [ServerOnly]
    [TickThreadOnly]
    [RequiresCapability(InstanceStore.Capability)]
    public static ItemInstanceRef? FindUid(ItemUid uid)
    {
        var store = UseUids("InstanceData.FindUid");
        if (uid.IsNone) throw new ArgumentException("no item id (ItemUid.None)", nameof(uid));
        return store.FindUid(uid.Value);
    }

    internal static InstanceStore UseUids(string api)
    {
        Services.RequireTickThread(api);
        if (JoinedClient) throw new KilnUnavailableException(Capability, UidClientReason);
        if (!SavesRuntime.Ensure()) throw new KilnUnavailableException(Capability, "kiln.saves is not loaded");
        var store = SavesRuntime.Store.Instances;
        store.RequireWorld();
        if (!SavesRuntime.WorldDataReady)
            throw new KilnUnavailableException(Capability, InstanceCapabilities.WaitingText);
        SavesRuntime.Store.EnsureOpen();
        InstanceCommand.Ensure();  // /instances lists, claims and discards the ids' records, also for a mod that declares no key
        return store;
    }
}

public static partial class ItemInstanceDataExtensions
{
    /// <summary>The item's own id (<see cref="ItemUid"/>), drawn by Kiln now when it has none: a random one, never another
    /// item's, never made from its slot or entity. From then on it stays with the item as an <see cref="InstanceData"/>
    /// value does (moves Kiln sees, saves, restarts, rejoins); the next save writes it with the world. Since
    /// 0.2.0-dev.32.35.</summary>
    /// <remarks>An item without an item entity of its own (a plain stack: wood, arrows) has no <see cref="ItemInstanceRef"/>
    /// (its slot's <c>Ref</c> is <see cref="ItemInstanceRef.None"/>), so it has no id. An item Kiln does not have under
    /// watch when it is crafted, copied or replaced (<c>Items.Replace</c>) is a new item: it has no id until asked, and then
    /// another one.</remarks>
    /// <exception cref="ArgumentException">A none ref (a plain stack, an empty slot), a stamp-less ref, or a stale one (the
    /// item is gone, or its entity id belongs to another item now).</exception>
    /// <exception cref="KilnUnavailableException"><c>saves.instance_data</c> is off, or a game client that runs no world of
    /// its own (item ids are the server's).</exception>
    /// <exception cref="InvalidOperationException">Not on the tick thread.</exception>
    [ServerOnly]
    [TickThreadOnly]
    [RequiresCapability(InstanceStore.Capability)]
    public static ItemUid GetUid(this ItemInstanceRef item) =>
        new(InstanceData.UseUids("ItemInstanceRef.GetUid").UidOf(item, assign: true)!.Value);

    /// <summary>The item's own id when it has one; nothing is drawn. False when it has none (never asked for, or its record
    /// was set aside), and for a stale ref. Since 0.2.0-dev.32.35.</summary>
    /// <param name="item">The item.</param>
    /// <param name="uid">Its id; <see cref="ItemUid.None"/> when false.</param>
    /// <exception cref="ArgumentException">A none ref (a plain stack, an empty slot) or a stamp-less one.</exception>
    /// <exception cref="KilnUnavailableException"><c>saves.instance_data</c> is off, or a game client that runs no world of
    /// its own (item ids are the server's).</exception>
    /// <exception cref="InvalidOperationException">Not on the tick thread.</exception>
    [ServerOnly]
    [TickThreadOnly]
    [RequiresCapability(InstanceStore.Capability)]
    public static bool TryGetUid(this ItemInstanceRef item, out ItemUid uid)
    {
        uid = ItemUid.None;
        if (InstanceData.UseUids("ItemInstanceRef.TryGetUid").UidOf(item, assign: false) is not { } id) return false;
        uid = new ItemUid(id);
        return true;
    }
}

/// <summary>An item id is on an item again: its record found its item after a load or a player's join
/// (<see cref="InstanceMatch.Exact"/>, <see cref="InstanceMatch.Moved"/>), or a claim or Build's undo put it on an item
/// (<see cref="InstanceMatch.Claimed"/>). Tick thread. Since 0.2.0-dev.32.35.</summary>
[ServerOnly]
public sealed class ItemUidRestoredEvent : KilnEvent
{
    internal ItemUidRestoredEvent(ItemUid uid, ItemInstanceRef item, InstanceMatch match, string detail)
    {
        Uid = uid;
        Item = item;
        Match = match;
        Detail = detail;
    }

    /// <summary>The id.</summary>
    public ItemUid Uid { get; }

    /// <summary>The item that carries it now.</summary>
    public ItemInstanceRef Item { get; }

    /// <summary>How its record found this item.</summary>
    public InstanceMatch Match { get; }

    /// <summary>Why this item, in words.</summary>
    public string Detail { get; }

    /// <summary>The event in one line, for a log: id, item and match.</summary>
    public override string ToString() => $"item id {Uid} on {Item} ({Match})";
}

/// <summary>An item id waits for its item, not on any item now: its holder was not found or left the game with it, its
/// player left with it, or no item of its holder fits its record. It comes back with <see cref="ItemUidRestoredEvent"/>.
/// Tick thread. Since 0.2.0-dev.32.35.</summary>
[ServerOnly]
public sealed class ItemUidParkedEvent : KilnEvent
{
    internal ItemUidParkedEvent(ItemUid uid, string holder, CharacterKey character, int flatSlot, ItemId item, InstanceParkReason reason, string detail)
    {
        Uid = uid;
        Holder = holder;
        Character = character;
        FlatSlot = flatSlot;
        Item = item;
        Reason = reason;
        Detail = detail;
    }

    /// <summary>The id.</summary>
    public ItemUid Uid { get; }

    /// <summary>The holder, in words (a template and position, or a character).</summary>
    public string Holder { get; }

    /// <summary>The character for a player's record; <see cref="CharacterKey.None"/> otherwise.</summary>
    public CharacterKey Character { get; }

    /// <summary>The flat slot it was saved at (link x 8 + index).</summary>
    public int FlatSlot { get; }

    /// <summary>The item type.</summary>
    public ItemId Item { get; }

    /// <summary>Why it waits.</summary>
    public InstanceParkReason Reason { get; }

    /// <summary>Why, in words.</summary>
    public string Detail { get; }

    /// <summary>The event in one line, for a log: id, item type, holder, slot and reason.</summary>
    public override string ToString() => $"item id {Uid} of {Item} waits in {Holder} slot {FlatSlot} ({Reason})";
}

/// <summary>An item id no longer goes with an item: the item was destroyed (<see cref="InstanceLossReason.Destroyed"/>),
/// its record was not found in 3 sessions (<see cref="InstanceLossReason.Unmatched"/>), dropped over the cap
/// (<see cref="InstanceLossReason.Capped"/>) or by an admin (<see cref="InstanceLossReason.Discarded"/>): gone for good,
/// never on another item. Or it was set aside because it was not certain which item it belongs to
/// (<see cref="InstanceLossReason.Ambiguous"/>): kept, never put on an item by itself; a claim (<see cref="InstanceData.Claim{T}"/>,
/// <c>/instances claim</c>) can put it back (<see cref="ItemUidRestoredEvent"/>, <see cref="InstanceMatch.Claimed"/>). Tick
/// thread. Since 0.2.0-dev.32.35.</summary>
[ServerOnly]
public sealed class ItemUidLostEvent : KilnEvent
{
    internal ItemUidLostEvent(ItemUid uid, ItemId item, ItemInstanceRef lastRef, InstanceLossReason reason, string detail)
    {
        Uid = uid;
        Item = item;
        LastRef = lastRef;
        Reason = reason;
        Detail = detail;
    }

    /// <summary>The id.</summary>
    public ItemUid Uid { get; }

    /// <summary>The item type.</summary>
    public ItemId Item { get; }

    /// <summary>The item as it was in this session (a destroyed item), <see cref="ItemInstanceRef.None"/> for a saved record.</summary>
    public ItemInstanceRef LastRef { get; }

    /// <summary>Why it no longer goes with an item.</summary>
    public InstanceLossReason Reason { get; }

    /// <summary>What happened, in words.</summary>
    public string Detail { get; }

    /// <summary>The event in one line, for a log: id, item type, reason and detail.</summary>
    public override string ToString() => $"item id {Uid} of {Item} lost ({Reason}): {Detail}";
}
