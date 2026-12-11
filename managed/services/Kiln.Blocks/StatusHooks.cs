// SPDX-License-Identifier: MIT
// What a status block asks of the server while the game runs (since 0.2.0-dev.32.37): its tags (BuffTags), its Kiln-applied
// modifiers (healing-received: Abilities.AddHealingReceivedWhile) and its onHitDealt trigger (Abilities.OnHitDealtWhile, which
// runs a program of the trigger's effects on what was hit, with the holder as the caster). Registered when the block's content
// is committed, forgotten when its mod makes its blocks again.
namespace Kiln;

internal static class StatusHooks
{
    private static readonly object Gate = new();
    private static readonly Dictionary<string, List<IDisposable>> ByMod = new(StringComparer.Ordinal);

    /// <summary>Tests: what a hit-dealt trigger runs (null: the program on the target, from the holder).</summary>
    internal static Action<Guid, EntityId, EntityId>? RunOverride;

    public static void Define(BlockContext ctx, Lowered low, string key, Guid guid, StatusBlock s)
    {
        var buff = BuffId.Of(guid);
        var mod = ctx.Mod.Id;
        var hooks = new List<Func<IDisposable>>();
        if (s.Tags is { Count: > 0 } tags)
            for (var i = 0; i < tags.Count; i++)
            {
                var tag = tags[i];
                if (tag.IsNone) throw new BlockError(ctx.Block, $"tags[{i}]", "a buff tag: \"poison\", \"fire\", \"frost\", \"slow\", \"bleed\", \"shroud\", \"stun\", \"wet\" or a mod's own");
                hooks.Add(() => BuffTags.Add(buff, tag, null));
            }
        foreach (var (stat, value) in s.Modifies)
            if (stat.Virtual && ReferenceEquals(stat, Stat.HealingReceived))
                hooks.Add(() => BuffHealing.Add(buff, value, null));
        if (s.OnHitDealt is { } trigger)
        {
            if (trigger.Effects is not { Count: > 0 }) throw new BlockError(ctx.Block, "onHitDealt.effects", "a trigger needs at least one effect");
            if (trigger.Hits is < 1) throw new BlockError(ctx.Block, "onHitDealt.hits", $"{trigger.Hits} is less than 1");
            var program = TargetProgram(ctx, low, $"{key}.hitDealt", trigger.Effects, "onHitDealt.effects");
            var options = new HitDealtOptions { Hits = trigger.Hits, Attacks = trigger.Attacks, Consume = trigger.Consume };
            var name = ctx.Block;
            hooks.Add(() => Abilities.HitTriggers.Add(buff, h => Run(program, h.Holder, h.Target, name), options, null));
            low.Json["onHitDealt"] = $"{(trigger.Hits is { } n ? $"next {n} hits" : "every hit")}{(trigger.Attacks != AttackCategories.None ? $" ({trigger.Attacks})" : "")}{(trigger.Consume ? ", consumed" : "")}";
        }
        if (s.Tags is { Count: > 0 }) low.Json["tags"] = string.Join(", ", s.Tags.Select(t => t.Name));
        if (hooks.Count == 0) return;
        low.AfterCommit(() =>
        {
            var made = hooks.Select(h => h()).ToList();
            lock (Gate)
            {
                if (!ByMod.TryGetValue(mod, out var list)) ByMod[mod] = list = new();
                list.AddRange(made);
            }
        });
    }

    /// <summary>A tag from a mod's <c>blocks/*.json</c> <c>"buffTags"</c>: until the mod makes its blocks again.</summary>
    public static void AddTag(string mod, BuffId buff, BuffTag tag)
    {
        var made = BuffTags.Add(buff, tag, null);
        lock (Gate)
        {
            if (!ByMod.TryGetValue(mod, out var list)) ByMod[mod] = list = new();
            list.Add(made);
        }
    }

    /// <summary>A mod is making its blocks again: its statuses' hooks go.</summary>
    public static void Forget(string mod)
    {
        List<IDisposable>? list;
        lock (Gate)
            if (!ByMod.Remove(mod, out list)) return;
        foreach (var d in list) d.Dispose();
    }

    internal static int CountOf(string mod)
    {
        lock (Gate) return ByMod.TryGetValue(mod, out var list) ? list.Count : 0;
    }

    /// <summary>A program run from the holder on a target given as a config: the effects' target is what was hit, their caster
    /// the holder.</summary>
    private static Guid TargetProgram(BlockContext ctx, Lowered low, string key, IReadOnlyList<EffectRef> effects, string path)
    {
        var b = new ProgramBuilder(key);
        var em = new EffectEmitter(b, ctx);
        var target = b.V("target", ImpactType.Entity, default, EffectEmitter.CfgTarget);
        b.BeginCode();
        b.Call("getRoot", null, em.Caster);
        b.Pop();
        em.OnTarget(effects, target, path);
        b.DestroySelf();
        b.Halt();
        b.BeginShutdown();
        em.EmitShutdown();
        b.Halt();
        var (g, blob) = ctx.Build(b);
        low.Program(g, key, blob, b.Listing.ToString());
        return g;
    }

    private static void Run(Guid program, EntityId holder, EntityId target, string block)
    {
        if (RunOverride is { } f)
        {
            f(program, holder, target);
            return;
        }
        if (!World.Exists(target) || World.Position(target) is not { } at) return;
        var started = Abilities.RunProgram(program, at, new ImpactOptions
        {
            Root = holder, Tag = "blocks-hitdealt",
            Configs = new ImpactConfigs { [$"0x{EffectEmitter.CfgTarget:x8}"] = target },
        });
        if (started.IsFaulted) BlocksBridge.Log(LogLevel.Warn, $"blocks: block {block}: its onHitDealt did not start on {target}: {started.Exception?.GetBaseException().Message}");
    }
}
