// SPDX-License-Identifier: MIT
// Spells in C# (spells-registry-builder, 32.37): one definition makes the spell item (like a game spell or a look's), its cast, what it launches and
// what that does, and its eternal twin. The JSON form is the "spells" section of blocks/*.json (the same SpellBlock). docs/kiln/modding/spells.md.
namespace Kiln;

/// <summary>Spells as one definition: <c>Spells.Define("ember", new SpellBlock { ... })</c> makes the spell's item, its cast, what it launches and what that
/// does, its perks and rarity, and its eternal twin. The spell is the game's own kind of data, so tooltips, perks, rarity upgrades and rolled attributes work
/// as on the game's spells. It is a new item: players need Kiln to see it (the mod's <c>clients</c> is at least <c>kiln</c>). The same as
/// <see cref="Blocks.Define{T}"/> with a <see cref="SpellBlock"/> and as the "spells" section of <c>blocks/*.json</c>.</summary>
public static class Spells
{
    /// <summary>Defines a spell as the calling mod's (see <see cref="SpellBlock"/>). The handle names its item and its eternal twin's.</summary>
    /// <param name="name">The block name: the spell's id is <c>&lt;mod&gt;:&lt;name&gt;</c>, its twin's <c>&lt;mod&gt;:&lt;name&gt;-eternal</c>.</param>
    /// <param name="spell">What the spell is.</param>
    /// <exception cref="BlockError">The block is wrong; nothing of it was registered.</exception>
    public static SpellHandle Define(string name, SpellBlock spell) => (SpellHandle)Blocks.Define(name, spell);
}

/// <summary>What <see cref="Spells.Define"/> (or <see cref="Blocks.Define{T}"/> with a <see cref="SpellBlock"/>) made: the spell's item, as any block handle
/// names it (<see cref="BlockHandle.Id"/> is its item id), and its eternal twin's.</summary>
public sealed class SpellHandle : BlockHandle<SpellBlock>
{
    internal SpellHandle(string mod, string name, Guid guid, string gameName, SpellBlock block, SpellItem? eternal) : base(mod, name, guid, gameName, block) =>
        Eternal = eternal;

    /// <summary>The eternal twin's item (<see cref="SpellBlock.Eternal"/>); null for a spell without one.</summary>
    public SpellItem? Eternal { get; }

    /// <summary>The spell's name as players read it on its item (<see cref="SpellBlock.Name"/>).</summary>
    public string DisplayName => Block.Name;
}

/// <summary>One item a spell made (its eternal twin): its GUID, the game's debug name, its registry id and the name players read.</summary>
/// <param name="Guid">The item's GUID.</param>
/// <param name="GameName">The item's debug name in the game (<c>&lt;mod&gt;.&lt;name&gt;-eternal</c>): what an <see cref="ItemRef"/> takes.</param>
/// <param name="RegistryId">Its id in the items registry (<c>&lt;mod&gt;:&lt;name&gt;-eternal</c>).</param>
/// <param name="DisplayName">Its name as players read it (<see cref="EternalSpell.Name"/>, by default "Eternal " and the spell's name).</param>
public sealed record SpellItem(Guid Guid, string GameName, string RegistryId, string DisplayName)
{
    /// <summary>The item's 32-bit id, as the game names it.</summary>
    public uint Id => BlockIds.Fnv(Guid);
    /// <summary>The item, for a recipe's or a loot table's <see cref="ItemRef"/>.</summary>
    public static implicit operator ItemRef(SpellItem item) => new(item.GameName);
    /// <summary>The registry id.</summary>
    public override string ToString() => RegistryId;
}
