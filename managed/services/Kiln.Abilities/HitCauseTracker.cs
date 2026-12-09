// SPDX-License-Identifier: MIT
using System.Buffers.Binary;
using System.Reflection;

namespace Kiln;

/// <summary>Bounded, world-scoped attribution snapshot cache for Ask 1/Ask 3 (<see cref="Abilities.CauseOf"/>,
/// <see cref="Abilities.OwnerPlayerOf"/>). Zero overhead when unused: hooks native spawn/impact/equipment events only
/// after a mod first queries <see cref="Abilities.CauseOf"/>, <see cref="Abilities.OwnerPlayerOf"/>, or calls
/// <see cref="Abilities.EnableOwnerResolution"/>.</summary>
internal static class HitCauseTracker
{
    internal const int MaxSnapshots = 32768;

    private static int _active;
    private static int _nativeBuffObserved;
    private static int _combatResolverWired;
    private static long _lastSession = long.MinValue;
    private static ulong _lastEquipStep = ulong.MaxValue;
    private static readonly object Lock = new();

    private static readonly BoundedMap<uint, SourceSnap> ByEntity = new(MaxSnapshots);
    private static readonly BoundedMap<uint, SourceSnap> ByImpact = new(MaxSnapshots);
    private static readonly Dictionary<uint, EquipSnap> EquipByEntity = new();
    private static readonly Dictionary<uint, PerkSnap> PerkByEntity = new();
    private static readonly Dictionary<uint, GemSnap> GemByEntity = new();

    // Optional test overrides (reset cleanly in ResetForTest).
    internal static Func<ItemId, string?>? TestItemDisplayNameResolver { get; set; }
    internal static Func<uint, string?>? TestSkillDisplayNameResolver { get; set; }

    internal static bool IsActive => Volatile.Read(ref _active) != 0;

    internal sealed class SourceSnap
    {
        public EntityId Entity;
        public EntityId Spawner;
        public EntityId OwnerPlayer;
        public ItemId Item;
        public uint SkillId;
        public uint ImpactId;
        public uint ProgramId;
        public string? TemplateName;
        public uint PerkId;
        public bool IsDoT;
        public bool IsProc;
        public bool IsGem;
        public bool IsMod;
        public bool IsSummon;
        public bool IsAmmo;
    }

    internal readonly record struct EquipSnap(EntityId OwnerPlayer, ItemId Item);
    internal readonly record struct PerkSnap(EntityId OwnerPlayer, ItemId CarrierItem, uint PerkId);
    internal readonly record struct GemSnap(EntityId OwnerPlayer, ItemId GemItem, ItemId CarrierItem);

    internal static void EnsureActive()
    {
        EnsureSessionCurrent();
        if (Volatile.Read(ref _active) == 0 && Interlocked.Exchange(ref _active, 1) == 0)
        {
            Spawn.EnsureOwnerListener();
            Spawn.InternalOwnerObserved += OnSpawnOwnerObserved;
            AbilitiesDispatch.Ensure();
            AbilitiesDispatch.Tick += OnTick;
            TryObserveNativeApplyBuff();
        }
        TryWireCombatResolver();
    }

    internal static void ResetForTest(bool deactivate = false)
    {
        lock (Lock)
        {
            ByEntity.Clear();
            ByImpact.Clear();
            EquipByEntity.Clear();
            PerkByEntity.Clear();
            GemByEntity.Clear();
            _lastSession = Lifecycle.ServerSession;
            _lastEquipStep = ulong.MaxValue;
            TestItemDisplayNameResolver = null;
            TestSkillDisplayNameResolver = null;
        }
        if (deactivate && Interlocked.Exchange(ref _active, 0) != 0)
        {
            Spawn.InternalOwnerObserved -= OnSpawnOwnerObserved;
            AbilitiesDispatch.Tick -= OnTick;
        }
    }

    private static void TryObserveNativeApplyBuff()
    {
        if (Volatile.Read(ref _nativeBuffObserved) != 0) return;
        unsafe
        {
            var t = AbilitiesNative.T;
            if (t == null || t->NativeObserve == null) return;
            if (Interlocked.Exchange(ref _nativeBuffObserved, 1) == 0)
            {
                t->NativeObserve(AbilitiesNative.Fnv("applyBuff"), 1);
            }
        }
    }

    // Safely attaches Abilities.OwnerPlayerOf to Kiln.Combat's OwnerPlayerResolver when present (Lane DM-1 seam).
    internal static void TryWireCombatResolver()
    {
        if (Volatile.Read(ref _combatResolverWired) != 0) return;
        try
        {
            var combatAsm = typeof(EntityDamagedEvent).Assembly;
            foreach (var type in combatAsm.GetTypes())
            {
                var prop = type.GetProperty("OwnerPlayerResolver", BindingFlags.Static | BindingFlags.Public | BindingFlags.NonPublic);
                if (prop != null && prop.CanWrite && prop.PropertyType == typeof(Func<EntityId, EntityId, uint, EntityId>))
                {
                    Func<EntityId, EntityId, uint, EntityId> fn = ResolveCombatOwner;
                    prop.SetValue(null, fn);
                    Interlocked.Exchange(ref _combatResolverWired, 1);
                    return;
                }
                var field = type.GetField("OwnerPlayerResolver", BindingFlags.Static | BindingFlags.Public | BindingFlags.NonPublic);
                if (field != null && field.FieldType == typeof(Func<EntityId, EntityId, uint, EntityId>))
                {
                    Func<EntityId, EntityId, uint, EntityId> fn = ResolveCombatOwner;
                    field.SetValue(null, fn);
                    Interlocked.Exchange(ref _combatResolverWired, 1);
                    return;
                }
            }
        }
        catch (Exception)
        {
            // Lane DM-1's OwnerPlayerResolver field is wired cleanly after integration; absent until then.
        }
    }

    private static EntityId ResolveCombatOwner(EntityId attacker, EntityId source, uint impactId)
    {
        if (!source.IsNone && Abilities.OwnerPlayerOf(source) is { IsNone: false } fromSource) return fromSource;
        if (!attacker.IsNone && Abilities.OwnerPlayerOf(attacker) is { IsNone: false } fromAttacker) return fromAttacker;
        if (impactId != 0)
        {
            var cause = Resolve(attacker, source, impactId, 0);
            if (!cause.OwnerPlayer.IsNone) return cause.OwnerPlayer;
        }
        return EntityId.None;
    }

    private static void EnsureSessionCurrent()
    {
        var sess = Lifecycle.ServerSession;
        if (Volatile.Read(ref _lastSession) == sess) return;
        lock (Lock)
        {
            if (_lastSession == sess) return;
            ByEntity.Clear();
            ByImpact.Clear();
            EquipByEntity.Clear();
            PerkByEntity.Clear();
            GemByEntity.Clear();
            _lastSession = sess;
            _lastEquipStep = ulong.MaxValue;
        }
    }

    private static void OnTick(ulong step)
    {
        EnsureSessionCurrent();
        if (!IsActive) return;
        TryObserveNativeApplyBuff();
        if (_lastEquipStep == step || (step % 25 != 0 && EquipByEntity.Count > 0)) return;
        _lastEquipStep = step;
        RefreshEquipmentSnapshots();
    }

    private static void OnSpawnOwnerObserved(EntitySpawnedByOwnerEvent ev)
    {
        EnsureSessionCurrent();
        RecordSpawnEvent(ev);
    }

    internal static void RecordSpawnEvent(EntitySpawnedByOwnerEvent ev)
    {
        if (ev.Spawned.IsNone) return;
        var snap = new SourceSnap
        {
            Entity = ev.Spawned,
            Spawner = ev.Spawner,
            OwnerPlayer = ev.OwnerPlayer,
            Item = ev.Item,
            SkillId = ev.SkillId,
            ImpactId = ev.ImpactId,
            ProgramId = ev.ProgramId,
            TemplateName = ev.TemplateName,
            IsAmmo = (ev.Flags & Spawn.OwnerFlagAmmoItem) != 0,
            IsMod = Spawn.WasSpawnedByMod(ev.Spawned),
        };
        ClassifyFromSpawn(snap);
        StoreSnapshot(snap);
    }

    internal static void RecordImpactStarted(uint impactId, uint programId, EntityId self, EntityId parent, EntityId root)
    {
        EnsureSessionCurrent();
        if (!IsActive) return;

        var snap = new SourceSnap
        {
            Entity = self,
            Spawner = !parent.IsNone ? parent : root,
            OwnerPlayer = root.IsPlayer ? root : (parent.IsPlayer ? parent : EntityId.None),
            ImpactId = impactId,
            ProgramId = programId,
        };

        if (!self.IsNone)
        {
            snap.IsMod = Spawn.WasSpawnedByMod(self);
            if (Spawn.TryGetOwnerInfo(self, out var ownerRec))
            {
                if (!ownerRec.OwnerPlayer.IsNone) snap.OwnerPlayer = ownerRec.OwnerPlayer;
                if (!ownerRec.Spawner.IsNone) snap.Spawner = ownerRec.Spawner;
                if (!ownerRec.Item.IsNone) snap.Item = ownerRec.Item;
                if (ownerRec.SkillId != 0) snap.SkillId = ownerRec.SkillId;
                if (string.IsNullOrEmpty(snap.TemplateName)) snap.TemplateName = ownerRec.TemplateName;
                snap.IsAmmo = (ownerRec.Flags & Spawn.OwnerFlagAmmoItem) != 0;
            }
            if (World.Available)
            {
                try
                {
                    ReadImpactEcsInto(self, snap);
                }
                catch (Exception e) when (e is KilnUnavailableException or InvalidOperationException)
                {
                    // ECS reads disabled or mid-transition: rely on hook snapshots.
                }
            }
        }

        // Resolve owner/item/perk/gem through snapshotted equipment and ancestors before impact vanishes.
        EnrichFromAncestorsAndEquipment(snap);
        StoreSnapshot(snap);
    }

    internal static void RecordBuffApplied(EntityId casterEntity, uint impactId, uint programId, EntityId target)
    {
        EnsureSessionCurrent();
        if (!IsActive) return;

        SourceSnap? parentSnap = null;
        if (impactId != 0 || !casterEntity.IsNone)
        {
            parentSnap = ResolveSourceSnap(casterEntity, casterEntity, impactId);
        }
        var buffOwner = parentSnap?.OwnerPlayer ?? (!casterEntity.IsNone && casterEntity.IsPlayer ? casterEntity : Spawn.OwnerPlayerOf(casterEntity));
        var item = parentSnap?.Item ?? ItemId.None;

        var dotSnap = new SourceSnap
        {
            Entity = EntityId.None,
            Spawner = !casterEntity.IsNone ? casterEntity : (parentSnap?.Entity ?? EntityId.None),
            OwnerPlayer = buffOwner,
            Item = item,
            ImpactId = impactId,
            ProgramId = programId,
            TemplateName = parentSnap?.TemplateName,
            IsDoT = true,
            IsMod = parentSnap?.IsMod ?? false,
        };

        if (impactId != 0)
        {
            lock (Lock)
            {
                if (ByImpact.TryGet(impactId, out var existing))
                {
                    existing.IsDoT = true;
                    if (existing.OwnerPlayer.IsNone) existing.OwnerPlayer = buffOwner;
                    if (existing.Item.IsNone) existing.Item = item;
                }
                else
                {
                    ByImpact.Set(impactId, dotSnap);
                }
            }
        }
        // Snapshot the caster/target relation if the buff later pulses from target or caster.
        if (!target.IsNone && !casterEntity.IsNone && !casterEntity.IsPlayer)
        {
            lock (Lock)
            {
                if (ByEntity.TryGet(casterEntity.Value, out var cs))
                {
                    cs.IsDoT = true;
                }
            }
        }
    }

    internal static void RecordSyntheticSnapshot(SourceSnap snap)
    {
        EnsureSessionCurrent();
        StoreSnapshot(snap);
    }

    internal static void RecordEquipmentForTest(EntityId player, ItemId slotItem, EntityId equipEntity,
        EntityId perkEntity = default, uint perkId = 0, ItemId gemItem = default, EntityId gemEntity = default)
    {
        EnsureSessionCurrent();
        lock (Lock)
        {
            if (!equipEntity.IsNone && !slotItem.IsNone) EquipByEntity[equipEntity.Value] = new EquipSnap(player, slotItem);
            if (!perkEntity.IsNone && !slotItem.IsNone) PerkByEntity[perkEntity.Value] = new PerkSnap(player, slotItem, perkId);
            if (!gemEntity.IsNone && !gemItem.IsNone) GemByEntity[gemEntity.Value] = new GemSnap(player, gemItem, slotItem);
        }
    }

    internal static EntityId TryGetCachedOwner(EntityId entity)
    {
        if (entity.IsNone) return EntityId.None;
        if (entity.IsPlayer) return entity;
        EnsureSessionCurrent();
        lock (Lock)
        {
            if (ByEntity.TryGet(entity.Value, out var s) && !s.OwnerPlayer.IsNone) return s.OwnerPlayer;
            if (EquipByEntity.TryGetValue(entity.Value, out var eq)) return eq.OwnerPlayer;
            if (PerkByEntity.TryGetValue(entity.Value, out var pk)) return pk.OwnerPlayer;
            if (GemByEntity.TryGetValue(entity.Value, out var gm)) return gm.OwnerPlayer;
        }
        return EntityId.None;
    }

    internal static HitCause Resolve(EntityId attacker, EntityId source, uint impactId, uint programId)
    {
        EnsureSessionCurrent();

        SourceSnap? imp = null;
        SourceSnap? src = null;
        SourceSnap? atk = null;
        EquipSnap? eq = null;
        PerkSnap? pk = null;
        GemSnap? gm = null;

        lock (Lock)
        {
            if (impactId != 0) ByImpact.TryGet(impactId, out imp);
            if (!source.IsNone)
            {
                ByEntity.TryGet(source.Value, out src);
                if (EquipByEntity.TryGetValue(source.Value, out var e)) eq = e;
                if (PerkByEntity.TryGetValue(source.Value, out var p)) pk = p;
                if (GemByEntity.TryGetValue(source.Value, out var g)) gm = g;
            }
            if (!attacker.IsNone && !attacker.IsPlayer && attacker != source)
            {
                ByEntity.TryGet(attacker.Value, out atk);
                if (eq is null && EquipByEntity.TryGetValue(attacker.Value, out var e)) eq = e;
                if (pk is null && PerkByEntity.TryGetValue(attacker.Value, out var p)) pk = p;
                if (gm is null && GemByEntity.TryGetValue(attacker.Value, out var g)) gm = g;
            }
            if (imp is null && src is { ImpactId: > 0 } && ByImpact.TryGet(src.ImpactId, out var srcImp)) imp = srcImp;
        }

        // Fill any missing entity record from native kiln.spawn (any thread for hook records, ECS on tick).
        if (src is null && !source.IsNone && Spawn.TryGetOwnerInfo(source, out var srcRec))
        {
            src = SnapFromOwnerRecord(srcRec);
            StoreSnapshot(src);
        }
        if (atk is null && !attacker.IsNone && !attacker.IsPlayer && attacker != source &&
            Spawn.TryGetOwnerInfo(attacker, out var atkRec))
        {
            atk = SnapFromOwnerRecord(atkRec);
            StoreSnapshot(atk);
        }

        var originEntity = !source.IsNone ? source : (!attacker.IsNone && !attacker.IsPlayer ? attacker : EntityId.None);
        var effProg = FirstNonZero(programId, imp?.ProgramId ?? 0, src?.ProgramId ?? 0, atk?.ProgramId ?? 0);

        // Walk ancestor chain for equipment/perk/gem matches if direct lookup did not match.
        if (eq is null && pk is null && gm is null)
        {
            var hop = src?.Spawner ?? imp?.Spawner ?? atk?.Spawner ?? EntityId.None;
            for (var depth = 0; depth < 8 && !hop.IsNone; depth++)
            {
                lock (Lock)
                {
                    if (PerkByEntity.TryGetValue(hop.Value, out var p)) { pk = p; break; }
                    if (GemByEntity.TryGetValue(hop.Value, out var g)) { gm = g; break; }
                    if (EquipByEntity.TryGetValue(hop.Value, out var e)) { eq = e; break; }
                    hop = ByEntity.TryGet(hop.Value, out var anc) ? anc.Spawner : EntityId.None;
                }
            }
        }

        var owner = ResolveOwnerPlayer(attacker, source, imp, src, atk, eq, pk, gm, originEntity);
        var skillId = FirstNonZero(imp?.SkillId ?? 0, src?.SkillId ?? 0, atk?.SkillId ?? 0, 0);
        var item = FirstItem(
            gm?.GemItem ?? ItemId.None,
            imp?.Item ?? ItemId.None,
            src?.Item ?? ItemId.None,
            atk?.Item ?? ItemId.None,
            pk?.CarrierItem ?? ItemId.None,
            eq?.Item ?? ItemId.None);

        var isMod = (imp?.IsMod ?? false) || (src?.IsMod ?? false) || (atk?.IsMod ?? false) ||
                    (!source.IsNone && Spawn.WasSpawnedByMod(source)) ||
                    (!attacker.IsNone && !attacker.IsPlayer && Spawn.WasSpawnedByMod(attacker));
        var isDoT = (imp?.IsDoT ?? false) || (src?.IsDoT ?? false) || (atk?.IsDoT ?? false) ||
                    LooksLikeBuffTemplate(imp?.TemplateName) || LooksLikeBuffTemplate(src?.TemplateName);
        var isProc = pk is not null || (imp?.IsProc ?? false) || (src?.IsProc ?? false) || (imp?.PerkId ?? 0) != 0;
        var isGem = gm is not null || (imp?.IsGem ?? false) || (src?.IsGem ?? false) || (atk?.IsGem ?? false);
        var specificTemplate = PickSpecificTemplate(imp, src, atk);
        var isSummon = (src?.IsSummon ?? false) || (atk?.IsSummon ?? false) || (imp?.IsSummon ?? false) ||
                       LooksLikeSummonTemplate(specificTemplate) ||
                       (!attacker.IsNone && !attacker.IsPlayer && !owner.IsNone && !isDoT && !isProc && !isGem && !isMod);

        var kind = ClassifyKind(isMod, isDoT, skillId, isProc, isSummon, isGem, item, owner);
        var finalSkillId = kind == HitCauseKind.Skill ? skillId : 0u;

        // Skip generic wrapper template names when a specific parent, item, or skill exists.
        var outTemplate = specificTemplate;
        if (IsGenericTemplate(outTemplate))
        {
            if (!item.IsNone || finalSkillId != 0 || kind != HitCauseKind.Unknown) outTemplate = null;
        }

        var displayName = ResolveDisplayName(kind, item, finalSkillId, outTemplate);
        return new HitCause(owner, kind, item, finalSkillId, effProg, outTemplate, displayName, originEntity);
    }

    private static HitCauseKind ClassifyKind(bool isMod, bool isDoT, uint skillId, bool isProc, bool isSummon,
        bool isGem, ItemId item, EntityId owner)
    {
        if (isMod) return HitCauseKind.Mod;
        if (isDoT) return HitCauseKind.DoT;
        if (skillId != 0) return HitCauseKind.Skill;
        if (isProc) return HitCauseKind.Proc;
        if (isSummon) return HitCauseKind.Summon;
        if (isGem) return HitCauseKind.Gem;
        if (!item.IsNone || !owner.IsNone) return HitCauseKind.Direct;
        return HitCauseKind.Unknown;
    }

    private static EntityId ResolveOwnerPlayer(EntityId attacker, EntityId source, SourceSnap? imp, SourceSnap? src,
        SourceSnap? atk, EquipSnap? eq, PerkSnap? pk, GemSnap? gm, EntityId originEntity)
    {
        if (imp is { OwnerPlayer.IsPlayer: true }) return imp.OwnerPlayer;
        if (src is { OwnerPlayer.IsPlayer: true }) return src.OwnerPlayer;
        if (atk is { OwnerPlayer.IsPlayer: true }) return atk.OwnerPlayer;
        if (eq is { } eqv && eqv.OwnerPlayer.IsPlayer) return eqv.OwnerPlayer;
        if (pk is { } pkv && pkv.OwnerPlayer.IsPlayer) return pkv.OwnerPlayer;
        if (gm is { } gmv && gmv.OwnerPlayer.IsPlayer) return gmv.OwnerPlayer;
        if (attacker.IsPlayer) return attacker;
        if (source.IsPlayer) return source;
        if (!originEntity.IsNone)
        {
            var p = Spawn.OwnerPlayerOf(originEntity);
            if (!p.IsNone) return p;
        }
        if (!attacker.IsNone && !attacker.IsPlayer)
        {
            var p = Spawn.OwnerPlayerOf(attacker);
            if (!p.IsNone) return p;
        }
        return EntityId.None;
    }

    private static string? PickSpecificTemplate(SourceSnap? imp, SourceSnap? src, SourceSnap? atk)
    {
        // Prefer specific non-generic template from the immediate entity or its parent/totem/summon chain.
        if (!IsGenericTemplate(atk?.TemplateName) && LooksLikeSummonTemplate(atk?.TemplateName)) return atk!.TemplateName;
        if (!IsGenericTemplate(src?.TemplateName)) return src!.TemplateName;
        if (!IsGenericTemplate(imp?.TemplateName)) return imp!.TemplateName;
        if (!IsGenericTemplate(atk?.TemplateName)) return atk!.TemplateName;

        // Walk ancestors of src / imp / atk in cache or native kiln.spawn for specific parent templates
        // (e.g., Totem shot Generic_Empty -> Player_Ally_Totem_Projectile_Fire).
        foreach (var start in new[] { src?.Spawner ?? EntityId.None, imp?.Spawner ?? EntityId.None, atk?.Spawner ?? EntityId.None })
        {
            var cur = start;
            for (var depth = 0; depth < 8 && !cur.IsNone && !cur.IsPlayer; depth++)
            {
                SourceSnap? anc = null;
                lock (Lock) ByEntity.TryGet(cur.Value, out anc);
                if (anc is null && Spawn.TryGetOwnerInfo(cur, out var rec))
                {
                    anc = SnapFromOwnerRecord(rec);
                    StoreSnapshot(anc);
                }
                if (anc is null) break;
                if (!IsGenericTemplate(anc.TemplateName)) return anc.TemplateName;
                cur = anc.Spawner;
            }
        }
        return imp?.TemplateName ?? src?.TemplateName ?? atk?.TemplateName;
    }

    private static string ResolveDisplayName(HitCauseKind kind, ItemId item, uint skillId, string? templateName)
    {
        if (!item.IsNone)
        {
            var itemName = TestItemDisplayNameResolver?.Invoke(item) ?? ResolveLiveItemName(item);
            if (!string.IsNullOrWhiteSpace(itemName)) return itemName;
        }
        if (kind == HitCauseKind.Skill && skillId != 0)
        {
            var skillName = TestSkillDisplayNameResolver?.Invoke(skillId) ?? DisplayNames.SkillNode(skillId).Name;
            if (!string.IsNullOrWhiteSpace(skillName)) return skillName;
        }
        if (!string.IsNullOrWhiteSpace(templateName) && !IsGenericTemplate(templateName))
        {
            var readable = DisplayNames.FromDebugName(templateName);
            if (!string.IsNullOrWhiteSpace(readable)) return readable;
        }
        return kind switch
        {
            HitCauseKind.Direct => "Weapon",
            HitCauseKind.Summon => "Summon",
            HitCauseKind.DoT => "Damage Over Time",
            HitCauseKind.Proc => "Proc",
            HitCauseKind.Skill => "Skill",
            HitCauseKind.Gem => "Gem",
            HitCauseKind.Mod => "Mod",
            _ => "Unknown",
        };
    }

    private static string? ResolveLiveItemName(ItemId item)
    {
        if (Items.Available && Items.Get(item) is { DisplayName.Length: > 0 } info) return info.DisplayName;
#pragma warning disable KILNX033 // fallback to the game-item catalog when item registry is not loaded
        if (GameItemCatalog.Get(item) is { DisplayName.Length: > 0 } cat) return cat.DisplayName;
#pragma warning restore KILNX033
        var fallback = DisplayNames.Item(item.Value, null).Name;
        return string.IsNullOrWhiteSpace(fallback) ? null : fallback;
    }

    private static void ReadImpactEcsInto(EntityId self, SourceSnap snap)
    {
        if (World.ReadBytes(self, "ImpactItemConfig") is { Length: >= 44 } ic)
        {
            var used = BinaryPrimitives.ReadUInt32LittleEndian(ic.AsSpan(8));
            var ammo = BinaryPrimitives.ReadUInt32LittleEndian(ic.AsSpan(28));
            var perk = BinaryPrimitives.ReadUInt32LittleEndian(ic.AsSpan(40));
            if (ammo != 0) { snap.Item = new ItemId(ammo); snap.IsAmmo = true; }
            else if (used != 0) { snap.Item = new ItemId(used); }
            if (perk != 0) { snap.PerkId = perk; snap.IsProc = true; }
        }
        if (World.ReadBytes(self, "SkillIdComponent") is { Length: >= 4 } sk)
        {
            var id = BinaryPrimitives.ReadUInt32LittleEndian(sk);
            if (id != 0) snap.SkillId = id;
        }
        if (World.ReadBytes(self, "ImpactHierarchy") is { Length: >= 16 } ih)
        {
            var parent = new EntityId(BinaryPrimitives.ReadUInt32LittleEndian(ih));
            var root = new EntityId(BinaryPrimitives.ReadUInt32LittleEndian(ih.AsSpan(4)));
            if (snap.Spawner.IsNone && !parent.IsNone) snap.Spawner = parent;
            if (snap.OwnerPlayer.IsNone && root.IsPlayer) snap.OwnerPlayer = root;
        }
        if (snap.Spawner.IsNone && World.ReadBytes(self, "DespawnLink") is { Length: >= 4 } dl)
        {
            var p = new EntityId(BinaryPrimitives.ReadUInt32LittleEndian(dl));
            if (!p.IsNone) snap.Spawner = p;
        }
        if (snap.OwnerPlayer.IsNone && World.ReadBytes(self, "OwnerRelationship") is { Length: >= 4 } orRel)
        {
            var o = new EntityId(BinaryPrimitives.ReadUInt32LittleEndian(orRel));
            if (o.IsPlayer) snap.OwnerPlayer = o;
            else if (snap.Spawner.IsNone && !o.IsNone) snap.Spawner = o;
        }
        if (World.ReadBytes(self, "WeaponReference") is { Length: >= 8 } wr)
        {
            var wEnt = new EntityId(BinaryPrimitives.ReadUInt32LittleEndian(wr));
            var wOwn = new EntityId(BinaryPrimitives.ReadUInt32LittleEndian(wr.AsSpan(4)));
            if (snap.OwnerPlayer.IsNone && wOwn.IsPlayer) snap.OwnerPlayer = wOwn;
            if (snap.Spawner.IsNone && !wEnt.IsNone) snap.Spawner = wEnt;
        }
    }

    private static void RefreshEquipmentSnapshots()
    {
        if (!World.Available || !GameTypes.Available) return;
        try
        {
            var layout = EquipmentLayout.Live();
            if (layout is null) return;
            var perkInfo = FindPerkArrayLayout();
            var players = World.Find("SlotSelection");
            if (players.Count == 0) return;

            var equipMap = new Dictionary<uint, EquipSnap>();
            var perkMap = new Dictionary<uint, PerkSnap>();
            var gemMap = new Dictionary<uint, GemSnap>();

            foreach (var player in players)
            {
                if (!player.IsPlayer) continue;
                var bytes = World.ReadBytes(player, "Equipment");
                if (bytes is null) continue;
                foreach (var row in layout.Parse(bytes))
                {
                    if (!row.CarrierItem.IsNone)
                    {
                        var slotStart = layout.ImpactsOffset + row.Slot * layout.Stride;
                        if (perkInfo.EntityOffset >= 0 && slotStart + perkInfo.EntityOffset + 4 <= bytes.Length)
                        {
                            var equipEnt = new EntityId(BinaryPrimitives.ReadUInt32LittleEndian(bytes.AsSpan(slotStart + perkInfo.EntityOffset)));
                            if (!equipEnt.IsNone) equipMap[equipEnt.Value] = new EquipSnap(player, row.CarrierItem);
                        }
                        if (perkInfo.PerksOffset >= 0 && perkInfo.PerkIdsOffset >= 0)
                        {
                            for (var p = 0; p < 5; p++)
                            {
                                var eo = slotStart + perkInfo.PerksOffset + p * 4;
                                var io = slotStart + perkInfo.PerkIdsOffset + p * 4;
                                if (eo + 4 > bytes.Length || io + 4 > bytes.Length) break;
                                var pe = BinaryPrimitives.ReadUInt32LittleEndian(bytes.AsSpan(eo));
                                var pi = BinaryPrimitives.ReadUInt32LittleEndian(bytes.AsSpan(io));
                                if (pe != 0) perkMap[pe] = new PerkSnap(player, row.CarrierItem, pi);
                            }
                        }
                    }
                }
                if (Items.Available)
                {
                    try
                    {
                        foreach (var g in GemReads.Equipped(GemReads.World, player))
                        {
                            if (!g.Impact.IsNone && !g.Socket.Gem.IsNone)
                            {
                                var carrierItem = equipMap.TryGetValue(g.Impact.Value, out var ce) ? ce.Item : ItemId.None;
                                gemMap[g.Impact.Value] = new GemSnap(player, g.Socket.Gem, carrierItem);
                            }
                        }
                    }
                    catch (KilnUnavailableException)
                    {
                        // Item instances not readable yet; equipment slot items remain valid.
                    }
                }
            }

            lock (Lock)
            {
                foreach (var kv in equipMap) EquipByEntity[kv.Key] = kv.Value;
                foreach (var kv in perkMap) PerkByEntity[kv.Key] = kv.Value;
                foreach (var kv in gemMap) GemByEntity[kv.Key] = kv.Value;
            }
        }
        catch (Exception e) when (e is KilnUnavailableException or InvalidOperationException)
        {
            // ECS / reflection unavailable this tick.
        }
    }

    private readonly record struct ItemImpactFieldOffsets(int EntityOffset, int PerksOffset, int PerkIdsOffset);

    private static ItemImpactFieldOffsets FindPerkArrayLayout()
    {
        var el = GameTypes.Find("ItemImpact");
        if (el is null) return new ItemImpactFieldOffsets(-1, -1, -1);
        var ent = el.Field("entityId")?.Offset ?? -1;
        var pe = el.Field("perkEntities")?.Offset ?? -1;
        var pi = el.Field("perkIds")?.Offset ?? -1;
        return new ItemImpactFieldOffsets(ent, pe, pi);
    }

    private static SourceSnap? ResolveSourceSnap(EntityId primary, EntityId fallback, uint impactId)
    {
        lock (Lock)
        {
            if (impactId != 0 && ByImpact.TryGet(impactId, out var im)) return im;
            if (!primary.IsNone && ByEntity.TryGet(primary.Value, out var pr)) return pr;
            if (!fallback.IsNone && ByEntity.TryGet(fallback.Value, out var fb)) return fb;
        }
        if (!primary.IsNone && Spawn.TryGetOwnerInfo(primary, out var rec))
        {
            var s = SnapFromOwnerRecord(rec);
            StoreSnapshot(s);
            return s;
        }
        return null;
    }

    private static void EnrichFromAncestorsAndEquipment(SourceSnap snap)
    {
        lock (Lock)
        {
            var cur = snap.Spawner;
            for (var depth = 0; depth < 8 && !cur.IsNone && !cur.IsPlayer; depth++)
            {
                if (PerkByEntity.TryGetValue(cur.Value, out var pk))
                {
                    snap.IsProc = true;
                    if (snap.PerkId == 0) snap.PerkId = pk.PerkId;
                    if (snap.Item.IsNone) snap.Item = pk.CarrierItem;
                    if (snap.OwnerPlayer.IsNone) snap.OwnerPlayer = pk.OwnerPlayer;
                }
                if (GemByEntity.TryGetValue(cur.Value, out var gm))
                {
                    snap.IsGem = true;
                    if (snap.Item.IsNone) snap.Item = gm.GemItem;
                    if (snap.OwnerPlayer.IsNone) snap.OwnerPlayer = gm.OwnerPlayer;
                }
                if (EquipByEntity.TryGetValue(cur.Value, out var eq))
                {
                    if (snap.Item.IsNone) snap.Item = eq.Item;
                    if (snap.OwnerPlayer.IsNone) snap.OwnerPlayer = eq.OwnerPlayer;
                }
                if (ByEntity.TryGet(cur.Value, out var anc))
                {
                    if (snap.OwnerPlayer.IsNone) snap.OwnerPlayer = anc.OwnerPlayer;
                    if (snap.Item.IsNone) snap.Item = anc.Item;
                    if (snap.SkillId == 0) snap.SkillId = anc.SkillId;
                    if (anc.IsDoT) snap.IsDoT = true;
                    if (anc.IsGem) snap.IsGem = true;
                    if (anc.IsProc) snap.IsProc = true;
                    if (anc.IsMod) snap.IsMod = true;
                    if (IsGenericTemplate(snap.TemplateName) && !IsGenericTemplate(anc.TemplateName))
                        snap.TemplateName = anc.TemplateName;
                    cur = anc.Spawner;
                }
                else
                {
                    break;
                }
            }
        }
        ClassifyFromSpawn(snap);
    }

    private static SourceSnap SnapFromOwnerRecord(SpawnOwnerRecord rec)
    {
        var s = new SourceSnap
        {
            Entity = rec.Entity,
            Spawner = rec.Spawner,
            OwnerPlayer = rec.OwnerPlayer,
            Item = rec.Item,
            SkillId = rec.SkillId,
            ImpactId = rec.ImpactId,
            ProgramId = rec.ProgramId,
            TemplateName = rec.TemplateName,
            IsAmmo = (rec.Flags & Spawn.OwnerFlagAmmoItem) != 0,
            IsMod = Spawn.WasSpawnedByMod(rec.Entity),
        };
        ClassifyFromSpawn(s);
        return s;
    }

    private static void ClassifyFromSpawn(SourceSnap snap)
    {
        if (LooksLikeBuffTemplate(snap.TemplateName)) snap.IsDoT = true;
        if (LooksLikeSummonTemplate(snap.TemplateName)) snap.IsSummon = true;
    }

    private static void StoreSnapshot(SourceSnap snap)
    {
        lock (Lock)
        {
            if (!snap.Entity.IsNone) ByEntity.Set(snap.Entity.Value, snap);
            if (snap.ImpactId != 0) ByImpact.Set(snap.ImpactId, snap);
        }
    }

    internal static bool IsGenericTemplate(string? name) =>
        string.IsNullOrWhiteSpace(name) ||
        name.Equals("Generic_Empty", StringComparison.OrdinalIgnoreCase) ||
        name.StartsWith("Generic_", StringComparison.OrdinalIgnoreCase) ||
        name.StartsWith("Base_Impact", StringComparison.OrdinalIgnoreCase);

    internal static bool LooksLikeSummonTemplate(string? name)
    {
        if (string.IsNullOrWhiteSpace(name)) return false;
        return name.Contains("Totem", StringComparison.OrdinalIgnoreCase) ||
               name.Contains("Player_Ally", StringComparison.OrdinalIgnoreCase) ||
               name.Contains("Summon", StringComparison.OrdinalIgnoreCase) ||
               name.Contains("_Skull", StringComparison.OrdinalIgnoreCase) ||
               name.Contains("_Wisp", StringComparison.OrdinalIgnoreCase);
    }

    internal static bool LooksLikeBuffTemplate(string? name)
    {
        if (string.IsNullOrWhiteSpace(name)) return false;
        return name.StartsWith("Buff_", StringComparison.OrdinalIgnoreCase) ||
               name.Contains("_Buff_", StringComparison.OrdinalIgnoreCase);
    }

    private static uint FirstNonZero(uint a, uint b, uint c, uint d) => a != 0 ? a : b != 0 ? b : c != 0 ? c : d;

    private static ItemId FirstItem(ItemId a, ItemId b, ItemId c, ItemId d, ItemId e, ItemId f) =>
        !a.IsNone ? a : !b.IsNone ? b : !c.IsNone ? c : !d.IsNone ? d : !e.IsNone ? e : f;

    private sealed class BoundedMap<TKey, TValue>(int capacity) where TKey : notnull
    {
        private readonly Dictionary<TKey, TValue> _map = new();
        private readonly Queue<TKey> _order = new();

        public bool TryGet(TKey key, out TValue value) => _map.TryGetValue(key, out value!);

        public void Set(TKey key, TValue value)
        {
            if (!_map.ContainsKey(key))
            {
                while (_map.Count >= capacity && _order.Count > 0)
                {
                    var old = _order.Dequeue();
                    _map.Remove(old);
                }
                _order.Enqueue(key);
            }
            _map[key] = value;
        }

        public void Clear()
        {
            _map.Clear();
            _order.Clear();
        }
    }
}
