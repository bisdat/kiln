// SPDX-License-Identifier: MIT
// kiln#166: the spell preview's live reads. Game data comes from the game's resources through kiln.assets and kiln.types
// (ReflectedResources, ResourceLayout: the same paths on every build, no per-build tables). The caster comes from
// kiln.abilities (attributes, live impact instances), kiln.world (Equipment), kiln.items and kiln.players. Tick thread.
using System.Buffers.Binary;

namespace Kiln;

/// <summary>The game data the preview reads, from the running game's resources; kept until the content generation changes.</summary>
internal sealed class LivePreviewData : IPreviewData
{
    private static LivePreviewData? _shared;
    private readonly ulong _generation;
    private readonly Dictionary<uint, PreviewItemData?> _items = new();
    private readonly Dictionary<Guid, PreviewTemplate?> _templates = new();
    private readonly Dictionary<Guid, ImpactProgramModel?> _programs = new();
    private readonly Dictionary<Guid, PreviewEffectData?> _perks = new();
    private readonly Dictionary<(Guid Sequence, Guid Placed), int[]> _sequences = new();  // the counts depend on the item's own entity
    private Dictionary<uint, (PreviewBuffData Data, PreviewEffectData Effect)>? _buffs;
    private Dictionary<uint, PreviewEffectData>? _nodes;
    private IReadOnlyList<PreviewAttrGroup>? _groups;
    private Dictionary<Guid, uint>? _categories;
    private float? _perPoint;
    private bool _perPointRead;

    private LivePreviewData(ulong generation) => _generation = generation;

    /// <summary>The reader for the content generation now (a pack that changes data starts a new one).</summary>
    internal static LivePreviewData Now()
    {
        var gen = Content.Status()?.Generation ?? 0;
        if (_shared is { } s && s._generation == gen) return s;
        return _shared = new LivePreviewData(gen);
    }

    private static T? Try<T>(Func<T?> read) where T : class
    {
        try
        {
            return read();
        }
        catch (Exception e) when (e is ArgumentException or InvalidDataException or KeyNotFoundException or NotSupportedException
                                      or InvalidCastException or OverflowException or FormatException or InvalidOperationException)
        {
            return null;
        }
    }

    private static ResourceLayout.Spot At(byte[] d, GameType root, string path) => ResourceLayout.Locate(d, root, path);

    private static byte[] Raw(byte[] d, GameType root, string path)
    {
        var s = At(d, root, path);
        return d.AsSpan(s.Offset, s.Type.Size).ToArray();
    }

    private static uint U32(byte[] d, GameType root, string path)
    {
        var s = At(d, root, path);
        return s.Type.Size switch
        {
            4 => BinaryPrimitives.ReadUInt32LittleEndian(d.AsSpan(s.Offset)),
            2 => BinaryPrimitives.ReadUInt16LittleEndian(d.AsSpan(s.Offset)),
            1 => d[s.Offset],
            _ => throw new InvalidDataException($"{path} is {s.Type.Size} bytes, not a 32-bit value"),
        };
    }

    private static Guid GuidAt(byte[] d, GameType root, string path) => Raw(d, root, path) is { Length: 16 } b ? new Guid(b) : throw new InvalidDataException($"{path} is not a GUID");

    private static int CountAt(byte[] d, GameType root, string path)
    {
        try
        {
            return ResourceLayout.Count(d, At(d, root, path), path);
        }
        catch (ResourcePathMiss)
        {
            return 0;
        }
    }

    /// <summary>A keen::impact::Configurations at <paramref name="path"/>: each simple config's raw value bytes by config id
    /// (what the game copies into a variable bound to it); a scaled config is null (its value depends on a level).</summary>
    internal static Dictionary<uint, byte[]?> ConfigsAt(byte[] d, GameType root, string path)
    {
        var r = new Dictionary<uint, byte[]?>();
        foreach (var (list, scaled) in new[] { ("simple", false), ("scaled", true) })
        {
            var p = $"{path}.{list}";
            var n = CountAt(d, root, p);
            for (var i = 0; i < n; i++)
            {
                var e = $"{p}[{i}]";
                var id = U32(d, root, e + ".configId");
                r[id] = scaled ? null : Raw(d, root, e + ".value");
            }
        }
        return r;
    }

    public PreviewItemData? Item(uint id)
    {
        if (_items.TryGetValue(id, out var known)) return known;
        return _items[id] = Try(() =>
        {
            if (Content.ItemData.Get(id) is not { } entry || ReflectedResources.Get(entry.Guid, "keen::ItemInfo") is not { } r) return null;
            var d = r.Bytes;
            var t = r.Type;
            var placed = GuidAt(d, t, "equipment.placedEntity");
            var perks = new List<Guid>();
            for (var i = 0; i < 5; i++) perks.Add(GuidAt(d, t, $"perkReferences[{i}]"));
            int spawns = 0, impacts = 0, others = 0, vary = 0;
            for (var i = 0; i < CountAt(d, t, "sequences"); i++)
            {
                var (s, im, o, v) = SequenceEvents(GuidAt(d, t, $"sequences[{i}].sequence"), placed);
                spawns += s;
                impacts += im;
                others += o;
                vary += v;
            }
            return new PreviewItemData(id, placed, GuidAt(d, t, "equipment.program"), ConfigsAt(d, t, "impactValues"), perks, spawns, impacts)
            {
                AmmoType = (int)U32(d, t, "ammunitionType"), OtherSpawns = others, SpawnsVary = vary,
            };
        });
    }

    // SpawnEntityEvents of the item's own entity (no template of its own, or the placed entity), SpawnImpact events,
    // SpawnEntityEvents of another template, and the own entity's SpawnEntityEvents that do not spawn exactly one entity each time
    private (int Spawns, int Impacts, int Others, int Vary) SequenceEvents(Guid sequence, Guid placed)
    {
        if (sequence == Guid.Empty) return (0, 0, 0, 0);
        if (!_sequences.TryGetValue((sequence, placed), out var counts))
        {
            counts = [0, 0, 0, 0];
            if (ReflectedResources.Get(sequence, "keen::actor::ActorSequenceResource") is { } r)
            {
                var d = r.Bytes;
                var t = r.Type;
                for (var i = 0; i < CountAt(d, t, "subSequences"); i++)
                    for (var j = 0; j < CountAt(d, t, $"subSequences[{i}].events"); j++)
                    {
                        var e = $"subSequences[{i}].events[{j}]";
                        var name = ResourceLayout.VariantOf(d, At(d, t, e), e)?.QualifiedName ?? "";
                        if (name.EndsWith("::SpawnEntityEvent", StringComparison.Ordinal))
                        {
                            var g = GuidAt(d, t, e + ".templateReference");
                            var own = g == Guid.Empty || g == placed;
                            counts[own ? 0 : 2]++;
                            if (own && !SpawnsOne(d, t, e)) counts[3]++;
                        }
                        else if (name.EndsWith("::SpawnImpact", StringComparison.Ordinal) && GuidAt(d, t, e + ".impact") != Guid.Empty)
                            counts[1]++;
                    }
            }
            _sequences[(sequence, placed)] = counts;
        }
        return (counts[0], counts[1], counts[2], counts[3]);
    }

    // a SpawnEntityEvent that spawns exactly one entity whenever its time comes: a count of 1..1, a chance of 1, no skill or entity
    // tag condition and no cap by the number of enemies (the event's fields on 26430253, 27054986 and 27094742). A field this build
    // does not have: not known to be one
    private static bool SpawnsOne(byte[] d, GameType t, string e)
    {
        try
        {
            if (U32(d, t, e + ".minSpawnCount") != 1 || U32(d, t, e + ".maxSpawnCount") != 1) return false;
            if (Raw(d, t, e + ".chance") is not { Length: 4 } c || !(BitConverter.ToSingle(c) >= 1f)) return false;
            if (GuidAt(d, t, e + ".requiredSkill") != Guid.Empty || GuidAt(d, t, e + ".forbiddenSkill") != Guid.Empty
                || GuidAt(d, t, e + ".requiredEntityTag") != Guid.Empty) return false;
            for (var k = 0; k < 4; k++)
                if (GuidAt(d, t, $"{e}.forbiddenTags[{k}].tag") != Guid.Empty) return false;
            return U32(d, t, e + ".maxSpawnByEnemyAmount") == 0;
        }
        catch (Exception x) when (x is ArgumentException or InvalidDataException)
        {
            return false;
        }
    }

    public PreviewTemplate? Template(Guid guid)
    {
        if (_templates.TryGetValue(guid, out var known)) return known;
        return _templates[guid] = Try(() =>
        {
            if (ReflectedResources.Get(guid, "keen::ecs::TemplateResource") is not { } r) return null;
            var d = r.Bytes;
            var t = r.Type;
            var program = Guid.Empty;
            long? life = null;
            IReadOnlyDictionary<uint, byte[]?> configs = new Dictionary<uint, byte[]?>();
            for (var i = 0; i < CountAt(d, t, "components"); i++)
            {
                var c = $"components[{i}]";
                var name = ResourceLayout.VariantOf(d, At(d, t, c), c)?.QualifiedName ?? "";
                if (name.EndsWith("ecs::Impact", StringComparison.Ordinal)) program = GuidAt(d, t, c + ".program");
                else if (name.EndsWith("ecs::LifeTime", StringComparison.Ordinal)) life = BinaryPrimitives.ReadInt64LittleEndian(Raw(d, t, c + ".lifeTime"));
                else if (name.EndsWith("ecs::ImpactConfiguration", StringComparison.Ordinal)) configs = ConfigsAt(d, t, c + ".configValues");
            }
            return new PreviewTemplate(guid, ResourceLayout.Read(d, At(d, t, "name"), "name") as string ?? guid.ToString(), program, life, configs);
        });
    }

    public ImpactProgramModel? Program(Guid guid)
    {
        if (guid == Guid.Empty) return null;
        if (_programs.TryGetValue(guid, out var known)) return known;
        return _programs[guid] = Try(() => ReflectedResources.Get(guid, "keen::ImpactProgram") is { } r ? ImpactProgramModel.Decode(r.Bytes) : null);
    }

    public PreviewEffectData? Perk(Guid guid)
    {
        if (guid == Guid.Empty) return null;
        if (_perks.TryGetValue(guid, out var known)) return known;
        return _perks[guid] = Try(() =>
        {
            if (ReflectedResources.Get(guid, "keen::Perk") is not { } r) return null;
            var d = r.Bytes;
            var id = Abilities.IdOf(guid);
            var entry = Content.Perks.Get(id);
            var (name, source) = entry is null ? (DisplayNames.FromDebugName(guid.ToString()), DisplayNameSource.Derived) : (entry.DisplayName, entry.DisplayNameSource);
            return new PreviewEffectData(entry is null ? $"0x{id:x8}" : "game:" + entry.Name.ToLowerInvariant(), name, source, PreviewEffectKind.Perk,
                GuidAt(d, r.Type, "impact"), ConfigsAt(d, r.Type, "impactValues"));
        });
    }

    private Dictionary<uint, (PreviewBuffData, PreviewEffectData)> Buffs() => _buffs ??= Try(() =>
    {
        var map = new Dictionary<uint, (PreviewBuffData, PreviewEffectData)>();
        foreach (var r in ReflectedResources.All("keen::BuffTypeCollectionResource"))
        {
            var d = r.Bytes;
            var t = r.Type;
            for (var i = 0; i < CountAt(d, t, "buffs"); i++)
            {
                var b = $"buffs[{i}]";
                var id = U32(d, t, b + ".buffTypeId");
                var (name, source) = DisplayNames.Buff(id);
                var impact = GuidAt(d, t, b + ".impact");
                var values = ConfigsAt(d, t, b + ".impactValues");
                map[id] = (new PreviewBuffData(id, BinaryPrimitives.ReadInt64LittleEndian(Raw(d, t, b + ".defaultLifeTime")), name, source) { Program = impact, Configs = values },
                    new PreviewEffectData($"0x{id:x8}", name, source, PreviewEffectKind.Buff, impact, values));
            }
        }
        return map;
    }) ?? new Dictionary<uint, (PreviewBuffData, PreviewEffectData)>();

    public PreviewBuffData? Buff(uint id) => Buffs().TryGetValue(id, out var b) ? b.Item1 : null;

    internal PreviewEffectData? BuffEffect(uint id) => Buffs().TryGetValue(id, out var b) ? b.Item2 : null;

    internal PreviewEffectData? Node(uint id) => (_nodes ??= Try(() =>
    {
        var map = new Dictionary<uint, PreviewEffectData>();
        foreach (var r in ReflectedResources.All("keen::SkillTreeResource"))
        {
            var d = r.Bytes;
            var t = r.Type;
            for (var i = 0; i < CountAt(d, t, "nodes"); i++)
            {
                var n = $"nodes[{i}]";
                var nid = U32(d, t, n + ".id");
                var (name, source) = DisplayNames.SkillNode(nid);
                map[nid] = new PreviewEffectData($"0x{nid:x8}", name, source, PreviewEffectKind.Talent, GuidAt(d, t, n + ".impactReference"),
                    ConfigsAt(d, t, n + ".configValues"));
            }
        }
        return map;
    }) ?? new Dictionary<uint, PreviewEffectData>()).GetValueOrDefault(id);

    public IReadOnlyList<PreviewAttrGroup> Groups => _groups ??= Try<IReadOnlyList<PreviewAttrGroup>>(() =>
    {
        var list = new List<PreviewAttrGroup>();
        foreach (var r in ReflectedResources.All("keen::AttributeContainerResource"))
        {
            var d = r.Bytes;
            var t = r.Type;
            for (var i = 0; i < CountAt(d, t, "attributes"); i++)
            {
                var a = $"attributes[{i}]";
                var ids = new uint[CountAt(d, t, a + ".ids")];
                for (var j = 0; j < ids.Length; j++) ids[j] = U32(d, t, $"{a}.ids[{j}]");
                var formulas = new uint[CountAt(d, t, a + ".structure")][];
                for (var j = 0; j < formulas.Length; j++)
                {
                    formulas[j] = new uint[CountAt(d, t, $"{a}.structure[{j}].calculation")];
                    for (var k = 0; k < formulas[j].Length; k++) formulas[j][k] = U32(d, t, $"{a}.structure[{j}].calculation[{k}]");
                }
                var root = CountAt(d, t, a + ".debugNames") > 0 ? ResourceLayout.Read(d, At(d, t, a + ".debugNames[0]"), a) as string : null;
                if (ids.Length > 0 && formulas.Length == ids.Length && root is { Length: > 0 }) list.Add(new PreviewAttrGroup(U32(d, t, a + ".type"), ids, formulas, root));
            }
        }
        return list;
    }) ?? [];

    public float? PerPoint
    {
        get
        {
            if (_perPointRead) return _perPoint;
            _perPointRead = true;
            try
            {
                if (Content.GameData(GameDataSection.Balance).Get("Balance") is { } b) _perPoint = (float)b.GetNumber("damageScalePerAttributePoint");
            }
            catch (Exception e) when (e is KeyNotFoundException or ArgumentException or InvalidOperationException or KilnUnavailableException)
            {
            }
            return _perPoint;
        }
    }

    public uint? CategoryMod(Guid category)
    {
        _categories ??= Try(() =>
        {
            var map = new Dictionary<Guid, uint>();
            foreach (var r in ReflectedResources.All("keen::ItemRegistryResource"))
            {
                var d = r.Bytes;
                var t = r.Type;
                for (var i = 0; i < CountAt(d, t, "weaponCategories"); i++)
                    map[GuidAt(d, t, $"weaponCategories[{i}].guid")] = Abilities.IdOf(GuidAt(d, t, $"weaponCategories[{i}].weaponCategory.damageMod"));
            }
            return map;
        }) ?? new Dictionary<Guid, uint>();
        return _categories.TryGetValue(category, out var id) ? id : null;
    }

    /// <summary>Every weapon category's damageMod attribute (the context revision hashes them).</summary>
    internal IEnumerable<uint> CategoryMods()
    {
        CategoryMod(Guid.Empty);
        return _categories!.Values;
    }
}

/// <summary>The caster as the preview needs it, read live.</summary>
internal static class PreviewCasterReader
{
    // the attributes a context revision covers besides every weapon category's damage mod: the hit's, the crit's, the
    // magic helper's, the cast times' and the spells' stat (Intelligence)
    internal const uint Intelligence = 0xf49706f0;

    internal static IEnumerable<uint> ContextAttributes(LivePreviewData data) =>
        new[] { SpellAnalysis.DamageMod, SpellAnalysis.CritChance, SpellAnalysis.CritDamageMod, SpellAnalysis.MagicDamageMod, SpellAnalysis.SpellChargeMod,
            SpellAnalysis.SpellFireMod, Intelligence }.Concat(SpellAnalysis.MagicPerType).Concat(data.CategoryMods());

    /// <summary>The raw bits of every slot of the groups holding the context's attributes, sorted by id; null when the
    /// attribute table is not readable.</summary>
    internal static IReadOnlyList<(uint Id, int Bits)>? ContextBits(EntityId actor, LivePreviewData data)
    {
        if (data.Groups.Count == 0) return null;
        var list = new List<(uint, int)>();
        foreach (var id in PreviewAttrs.Slots(data.Groups, ContextAttributes(data)).Order())
            if (data.Groups.FirstOrDefault(g => Array.IndexOf(g.Ids, id) >= 0) is { } g)
                list.Add((id, Abilities.Attributes.Get(actor, g.Root, id) ?? unchecked((int)0xdeadbeef)));
        return list;
    }

    /// <summary>One equipment impact slot: the item in it with its entity (pide), its own impact entity, its perk entities and
    /// ids, its gem's impact entity.</summary>
    internal sealed record Slot(ItemId Item, uint Pide, uint Own, uint[] Perks, uint[] PerkIds, uint Gem);

    /// <summary>One owned spell instance found in the caster's equipment, backpack or mod player storages.</summary>
    internal readonly record struct OwnedSpellCandidate(EntityId Entity, int Level, int PerksUnlocked, bool Equipped);

    internal static (int? Unlocked, string? Why) ResolveOwnedSpellUnlocked(IReadOnlyList<OwnedSpellCandidate> owned, int spellRank)
    {
        if (owned.Count == 0) return (null, null);
        // deduplicate by item entity id (preserving Equipped if seen in both Equipped and Items.Read)
        var byEntity = new Dictionary<EntityId, OwnedSpellCandidate>();
        foreach (var raw in owned)
        {
            var c = raw with { PerksUnlocked = Math.Max(0, raw.PerksUnlocked) };
            if (byEntity.TryGetValue(c.Entity, out var prev))
                byEntity[c.Entity] = prev with { Equipped = prev.Equipped || c.Equipped };
            else
                byEntity[c.Entity] = c;
        }
        var unique = byEntity.Values.ToList();
        foreach (var c in unique)
            if (c.Equipped) return (c.PerksUnlocked, null);
        if (spellRank > 0 && unique.Any(c => c.Level == spellRank))
            unique = unique.Where(c => c.Level == spellRank).ToList();
        var distinct = unique.Select(c => c.PerksUnlocked).Distinct().ToList();
        if (distinct.Count == 1) return (distinct[0], null);
        return (null, "the caster owns several instances of the spell with different unlocked perks (pass one to CombatPreview.PreviewSpellInstance)");
    }

    /// <summary>Find owned instances of <paramref name="spell"/> across the caster's spell slot, own inventories, and mod
    /// player storages registered with <see cref="Items.RegisterPlayerStorage"/>.</summary>
    internal static (int? Unlocked, string? Why) ReadOwnedSpellUnlocked(EntityId actor, ItemId spell, int spellRank) =>
        ReadOwnedSpellUnlocked(actor, spell, spellRank, Items.Read, Items.PlayerStorages.Of,
            r => ItemInstances.Read(r) is { } info ? (info.Record.Level, info.Record.PerksUnlocked) : null);

    /// <summary>The reason <see cref="ReadOwnedSpellUnlocked(EntityId, ItemId, int)"/> gives when no instance was found and
    /// one of the places it looks in could not be read.</summary>
    internal const string OwnedSpellUnreadable =
        "which perks of a spell that is not equipped are unlocked is not known (one of the caster's inventories or storages could not be read)";

    // A read of one place the caster's spells may lie in failed (kiln#253): the capability is off, the game said no
    // (InvalidOperationException "... failed (rc)"), or kiln.items cannot read the world yet. That place does not count;
    // the preview goes on (a refusal or a gap is a result, PreviewSpell never throws for it).
    private static bool Unreadable(Exception e) => e is NotSupportedException or InvalidOperationException;

    /// <summary>As <see cref="ReadOwnedSpellUnlocked(EntityId, ItemId, int)"/>, reading each holder with
    /// <paramref name="read"/> (<see cref="Items.Read"/>), the caster's storages with <paramref name="storages"/>
    /// (<see cref="Items.PlayerStorages.Of"/>) and an item's level and unlocked perks with <paramref name="instance"/>
    /// (item instances; the tests pass their own, the test kit models none).</summary>
    internal static (int? Unlocked, string? Why) ReadOwnedSpellUnlocked(EntityId actor, ItemId spell, int spellRank,
        Func<EntityId, InventoryContents?> read, Func<EntityId, IReadOnlyList<PlayerStorageInfo>> storages,
        Func<ItemInstanceRef, (int Level, int PerksUnlocked)?> instance)
    {
        var list = new List<OwnedSpellCandidate>();
        var failed = false;
        void Failed(Exception e)
        {
            if (e is not KilnUnavailableException) failed = true;  // a capability that is off: nothing there to count
        }
        void AddRef(ItemInstanceRef r, bool isEquipped)
        {
            if (r.IsNone || r.Item != spell) return;
            try
            {
                if (instance(r) is { } info)
                    list.Add(new OwnedSpellCandidate(r.Entity.Id, info.Level, info.PerksUnlocked, isEquipped));
            }
            catch (Exception e) when (Unreadable(e))
            {
                Failed(e);
            }
        }
        try
        {
            AddRef(Items.Equipped(actor, EquipmentSlot.Spell), true);
        }
        catch (Exception e) when (Unreadable(e))
        {
            Failed(e);
        }
        void ScanHolder(EntityId holder)
        {
            // a permanent PARKED row (a key no mod has registered now) has no holder: nothing to read
            if (holder.IsNone) return;
            try
            {
                if (read(holder) is not { } inv) return;
                foreach (var s in inv.Slots)
                    if (s.Item == spell && !s.Ref.IsNone) AddRef(s.Ref, false);
            }
            catch (Exception e) when (Unreadable(e))
            {
                Failed(e);
            }
        }
        ScanHolder(actor);
        IReadOnlyList<PlayerStorageInfo> rows;
        try
        {
            rows = storages(actor);
        }
        catch (Exception e) when (Unreadable(e))
        {
            Failed(e);
            rows = [];
        }
        foreach (var st in rows)
            ScanHolder(st.Holder);
        var owned = ResolveOwnedSpellUnlocked(list, spellRank);
        return owned is { Unlocked: null, Why: null } && failed ? (null, OwnedSpellUnreadable) : owned;
    }

    // Equipment.equipmentImpacts (keen::ecs::ItemImpact): the item, its own impact entity, its perk entities and ids, its gem's
    internal static IReadOnlyList<Slot>? Slots(EntityId actor)
    {
        if (GameTypes.Find("Equipment")?.Field("equipmentImpacts") is not { } impacts || impacts.Type.Resolved is not { Kind: GameTypeKind.StaticArray, Inner: { } inner } arr)
            return null;
        var el = inner.Resolved;
        if (el.Field("itemInstance") is not { } inst || inst.Type.Resolved.Field("itemId") is not { } item || inst.Type.Resolved.Field("pide") is not { } pide
            || el.Field("entityId") is not { } own
            || el.Field("perkEntities") is not { } perks || el.Field("perkIds") is not { } perkIds || el.Field("weaponGemImpactEntityId") is not { } gem)
            return null;
        if (Kiln.World.ReadBytes(actor, "Equipment") is not { } b) return null;
        var list = new List<Slot>();
        for (var i = 0; i < arr.ArrayLength; i++)
        {
            var at = impacts.Offset + i * el.Size;
            if (at + el.Size > b.Length) break;
            uint U(int o) => BinaryPrimitives.ReadUInt32LittleEndian(b.AsSpan(at + o));
            var n = perks.Type.Resolved.ArrayLength;
            list.Add(new Slot(new ItemId(U(inst.Offset + item.Offset)), U(inst.Offset + pide.Offset), U(own.Offset),
                Enumerable.Range(0, n).Select(k => U(perks.Offset + 4 * k)).ToArray(),
                Enumerable.Range(0, n).Select(k => U(perkIds.Offset + 4 * k)).ToArray(), U(gem.Offset)));
        }
        return list;
    }

    // the running impacts of one equipment slot: its own program, its perks, its gem, each with its instance's variables
    // (a worn item's perks and gem are the caster's gear, not the staff's: partKind names their rows)
    private static IEnumerable<PreviewRunning> Running(Slot s, string itemName, PreviewEffectKind ownKind, PreviewEffectKind? partKind = null)
    {
        IEnumerable<(uint Entity, string Id, string Name, DisplayNameSource Source, PreviewEffectKind Kind)> parts()
        {
            yield return (s.Own, $"{s.Item}", itemName, DisplayNameSource.Derived, ownKind);
            for (var i = 0; i < s.Perks.Length; i++)
            {
                var entry = Content.Perks.Get(s.PerkIds[i]);
                yield return (s.Perks[i], entry is null ? $"0x{s.PerkIds[i]:x8}" : "game:" + entry.Name.ToLowerInvariant(),
                    entry?.DisplayName ?? $"Perk 0x{s.PerkIds[i]:x8}", entry?.DisplayNameSource ?? DisplayNameSource.Derived, partKind ?? PreviewEffectKind.Perk);
            }
            yield return (s.Gem, $"{s.Item}.gem", $"{itemName}'s gem", DisplayNameSource.Derived, partKind ?? PreviewEffectKind.Gem);
        }
        foreach (var (entity, id, name, source, kind) in parts())
        {
            if (entity == 0 || Abilities.ImpactOf(new EntityId(entity)) is not { } impact || Abilities.Instance(impact.ImpactId) is not { } inst) continue;
            var vars = inst.Variables.OrderBy(v => v.Index).Select(v => inst.Read(v) ?? []).ToArray();
            yield return new PreviewRunning(new PreviewEffectData(id, name, source, kind, impact.Program, new Dictionary<uint, byte[]?>()), vars);
        }
    }

    private static bool IsSlotItem(Slot s, ItemInstanceRef r) => !r.IsNone && !s.Item.IsNone && s.Pide == r.Entity.Id.Value && s.Item == r.Item;

    private static bool HasRunningImpacts(Slot s) => s.Own != 0 || s.Gem != 0 || s.Perks.Any(p => p != 0);

    /// <summary>Where the held item and the equipped spell are in the equipment's impact slots, each found by its item entity, not
    /// assumed. Slot 0 is the held item's (equipment_impacts 0x145590): when a weapon is sheathed or disabled, the game clears
    /// slot 0 and slot 10 (Spell) cleanly while SlotSelection still reports the selected item — an empty slot 0 (with no stray
    /// running impact entities) means nothing is running in slot 0 (Held = -1), not a refusal. Slot 10 (Spell) is only filled
    /// when slot 0 holds a staff (ammunitionType == Spell): when slot 10 is cleanly empty (sheathed staff, bow or melee weapon
    /// held), no spell impacts are running (Spell = -1). A non-empty mismatch is still refused, never guessed.</summary>
    internal static (int Held, int Spell, string? Why) Locate(IReadOnlyList<Slot> slots, ItemInstanceRef held, ItemInstanceRef equipped, bool spellEquipped)
    {
        if (slots.Count == 0)
        {
            if (!held.IsNone || !equipped.IsNone)
                return (-1, -1, "the equipment's impact slots are empty, so which running effects are the held item's or the equipped spell's is not known");
            return (-1, -1, null);
        }
        var heldAt = -1;
        if (slots[0].Item.IsNone)
        {
            if (HasRunningImpacts(slots[0]))
                return (-1, -1, "the equipment's held impact slot has running effects while holding no item, so which running effects are the held item's is not known");
        }
        else
        {
            if (held.IsNone)
                return (-1, -1, $"the equipment's held impact slot holds {slots[0].Item} while no held item is reported, so which running effects are the held item's is not known");
            if (!IsSlotItem(slots[0], held))
                return (-1, -1, $"the held item {held.Item} is not in the equipment's held impact slot (slot 0 holds {slots[0].Item}), so which running effects are its is not known");
            heldAt = 0;
        }
        var spellAt = -1;
        for (var i = 1; i < slots.Count && !equipped.IsNone && spellAt < 0; i++)
            if (IsSlotItem(slots[i], equipped)) spellAt = i;
        if (equipped.IsNone)
        {
            if (slots.Count > 10 && (!slots[10].Item.IsNone || HasRunningImpacts(slots[10])))
                return (-1, -1, slots[10].Item.IsNone
                    ? "the equipment's spell impact slot has running effects while no spell is equipped, so which running effects are the spell's is not known"
                    : $"the equipment's spell impact slot holds {slots[10].Item} while no spell is equipped, so which running effects are the spell's is not known");
        }
        else if (spellAt < 0)
        {
            // in the game's 11-slot ImpactEquippedItems layout, slot 10 is Spell and is empty whenever no staff is active in slot 0
            // (sheathed staff, bow, melee weapon); if slot 10 is cleanly empty and no other slot holds the equipped spell item,
            // no spell impacts are running. Any non-empty slot 10 or conflicting spell slot is refused (even when spellEquipped is true).
            var slot10Clean = slots.Count > 10 && slots[10].Item.IsNone && !HasRunningImpacts(slots[10]);
            var noConflictingSpell = !slots.Skip(1).Any(s => s.Item == equipped.Item);
            if ((slot10Clean || (heldAt < 0 && slots.Count <= 10)) && noConflictingSpell)
                return (heldAt, -1, null);
            return (-1, -1, $"the equipped spell {equipped.Item} is not in the equipment's impact slots, so which running effects are its is not known");
        }
        else if (slots.Count > 10 && spellAt != 10 && (!slots[10].Item.IsNone || HasRunningImpacts(slots[10])))
        {
            return (-1, -1, $"the equipment's spell impact slot holds {slots[10].Item} while the equipped spell {equipped.Item} is in slot {spellAt}, so which running effects are the spell's is not known");
        }
        return (heldAt, spellAt, null);
    }

    internal sealed record SwapPlan(int HeldAt, int SpellAt, int ArrowAt, bool HeldChanges, bool SpellRunning, ItemInstanceRef Arrow);

    internal static (SwapPlan? Plan, string? Why) PlanSwap(IReadOnlyList<Slot> slots, ItemInstanceRef staff, ItemId spell,
        ItemInstanceRef spellInstance, ItemInstanceRef held, ItemInstanceRef equipped, Func<ItemInstanceRef> readArrow)
    {
        var spellMatchesEquipped = !equipped.IsNone && (!spellInstance.IsNone
            ? equipped.Entity == spellInstance.Entity && equipped.Item == spellInstance.Item
            : equipped.Item == spell);
        var (heldAt, spellAt, why) = Locate(slots, held, equipped, spellMatchesEquipped);
        if (why is not null) return (null, why);
        // a sheathed staff leaves slot 0 empty (heldAt < 0): its perks are NOT running in live attributes, so heldChanges is true
        // and the swap puts the previewed staff's perks on cleanly
        var staffRunning = heldAt >= 0 && IsSlotItem(slots[heldAt], staff);
        var heldChanges = !staffRunning;
        // similarly, a spell is running in live attributes ONLY when it actually occupies its equipmentImpacts slot
        var spellRunning = spellAt >= 0 && (!spellInstance.IsNone ? IsSlotItem(slots[spellAt], spellInstance) : slots[spellAt].Item == spell);
        // if holding a bow with a perked arrow active in slot 9 (equipmentImpacts[9]), swapping to a staff deactivates slot 9 too;
        // any non-empty slot 9 mismatch or stray running impact is refused rather than left in worn gear
        var arrowAt = -1;
        var arrow = ItemInstanceRef.None;
        if (heldChanges && slots.Count > 9 && 9 != spellAt && (!slots[9].Item.IsNone || HasRunningImpacts(slots[9])))
        {
            arrow = readArrow();
            if (slots[9].Item.IsNone)
                return (null, "the equipment's arrow impact slot has running effects while holding no arrow, so which running effects are the arrow's is not known");
            if (!IsSlotItem(slots[9], arrow))
                return (null, $"the equipment's arrow impact slot holds {slots[9].Item}, which does not match the equipped arrow {(arrow.IsNone ? "none" : arrow.Item.ToString())}, so which running effects are the arrow's is not known");
            arrowAt = 9;
        }
        return (new SwapPlan(heldAt, spellAt, arrowAt, heldChanges, spellRunning, arrow), null);
    }

    /// <summary>The caster for a preview of <paramref name="staff"/> and <paramref name="spell"/>; the second value is why
    /// it could not be read (then the first is null).</summary>
    internal static (PreviewCaster? Caster, string? Why) Read(EntityId actor, ItemInstanceRef staff, ItemId spell, ItemInstanceRef spellInstance, LivePreviewData data)
    {
        var held = Items.Held(actor);
        var equipped = Items.Equipped(actor, EquipmentSlot.Spell);
        var off = new List<PreviewRunning>();
        var worn = new List<PreviewRunning>();
        if (Slots(actor) is not { } slots) return (null, "the caster's Equipment (equipmentImpacts) is not readable on this build");
        // the held item's, the equipped spell's, and (when swapping off a bow) the active arrow's impact slots; the other
        // slots are the worn gear's, whose running effects stay (a proc or a held-weapon check among them is named)
        var (plan, why) = PlanSwap(slots, staff, spell, spellInstance, held, equipped, () => Items.Equipped(actor, EquipmentSlot.Arrow));
        if (plan is null) return (null, why);
        var (heldAt, spellAt, arrowAt, heldChanges, spellRunning, arrow) = plan;
        if (heldAt >= 0 && heldChanges)
            off.AddRange(Running(slots[heldAt], Content.Items.Get(held.Item)?.DisplayName ?? held.Item.ToString(), PreviewEffectKind.Staff));
        if (spellAt >= 0 && !spellRunning)
            off.AddRange(Running(slots[spellAt], Content.Items.Get(equipped.Item)?.DisplayName ?? equipped.Item.ToString(), PreviewEffectKind.Spell));
        if (arrowAt >= 0)
            off.AddRange(Running(slots[arrowAt], Content.Items.Get(arrow.Item)?.DisplayName ?? arrow.Item.ToString(), PreviewEffectKind.Spell));
        for (var i = 0; i < slots.Count; i++)
            if (i != heldAt && i != spellAt && i != arrowAt && i != 0 && !slots[i].Item.IsNone)
                worn.AddRange(Running(slots[i], Content.Items.Get(slots[i].Item)?.DisplayName ?? slots[i].Item.ToString(), PreviewEffectKind.CasterAttributes,
                    PreviewEffectKind.CasterAttributes));
        var standing = new List<PreviewEffectData>();
        try
        {
            foreach (var n in Progression.UnlockedNodes(actor))
                if (data.Node(n.Id) is { } e) standing.Add(e);
        }
        catch (KilnUnavailableException)
        {
            return (null, "the caster's talents are not readable");
        }
        try
        {
            foreach (var b in Abilities.BuffsOf(actor))
                if (data.BuffEffect(b.Id) is { } e && standing.All(x => x.Id != e.Id)) standing.Add(e);
        }
        catch (KilnUnavailableException)
        {
            return (null, "the caster's effects are not readable");
        }
        return (new PreviewCaster((component, id) => Abilities.Attributes.Get(actor, component, id), off, standing, heldChanges, spellRunning) { Worn = worn }, null);
    }
}
