// SPDX-License-Identifier: MIT
// An eternal twin's overrides (since 0.2.0-dev.32.37): its damage as a multiplier, its cast's numbers, its delivery's numbers by field name and
// extra effects. A twin that changes its delivery is lowered with a delivery of its own (Compiler.DefineEternal); the JSON shapes are here.
// docs/kiln/modding/spells.md "Eternal overrides".
using System.Reflection;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace Kiln;

internal static partial class Compiler
{
    /// <summary>A number of the twin's: its own, or the spell's times a factor. Null <paramref name="spell"/>: the spell has none Kiln knows.</summary>
    private static double EternalNumber(BlockContext ctx, EternalValue v, double? spell, string path, string none)
    {
        if (v.Value is { } own)
        {
            if (v.Mul != null) throw new BlockError(ctx.Block, path, "give a number of its own or { \"mul\": factor }, not both");
            if (!double.IsFinite(own)) throw new BlockError(ctx.Block, path, $"{own} is no number");
            return own;
        }
        if (v.Mul is not { } mul) throw new BlockError(ctx.Block, path, "give a number of its own or { \"mul\": factor }");
        if (!double.IsFinite(mul) || mul <= 0) throw new BlockError(ctx.Block, $"{path}.mul", $"{mul} must be more than 0");
        if (spell is not { } was) throw new BlockError(ctx.Block, $"{path}.mul", $"{none}: give a number of its own");
        return was * mul;
    }

    private static int Whole(BlockContext ctx, EternalValue v, double now, string path)
    {
        if (v.Mul == null && now != Math.Floor(now)) throw new BlockError(ctx.Block, path, $"{now} is no whole number");
        if (now is < int.MinValue or > int.MaxValue) throw new BlockError(ctx.Block, path, $"{now} is out of range");
        return (int)Math.Round(now, MidpointRounding.AwayFromZero);
    }

    /// <summary>The twin's damage, checked: one of kinds, amount and mul.</summary>
    private static void CheckEternalDamage(BlockContext ctx, EternalDamage d)
    {
        var given = (d.Kinds != null ? 1 : 0) + (d.Amount != null ? 1 : 0) + (d.Mul != null ? 1 : 0);
        if (given != 1) throw new BlockError(ctx.Block, "eternal.damage", "give one of: its own kinds ({ \"fire\": 60 }), an amount (a number) or a factor ({ \"mul\": 1.5 })");
        if (d.Amount is { } a && (!double.IsFinite(a) || a <= 0)) throw new BlockError(ctx.Block, "eternal.damage", $"{a} must be more than 0");
        if (d.Mul is { } m && (!double.IsFinite(m) || m <= 0)) throw new BlockError(ctx.Block, "eternal.damage.mul", $"{m} must be more than 0");
    }

    /// <summary>A damage's kinds (and, for a factor, its structure damage) times <paramref name="f"/>.</summary>
    private static DamageBlock Scaled(DamageBlock d, double f, bool structure) => d with
    {
        Cut = (float)(d.Cut * f), Pierce = (float)(d.Pierce * f), Blunt = (float)(d.Blunt * f), Fire = (float)(d.Fire * f), Ice = (float)(d.Ice * f),
        Shroud = (float)(d.Shroud * f), Lightning = (float)(d.Lightning * f), Poison = (float)(d.Poison * f),
        Wood = structure ? (int)Math.Round(d.Wood * f) : d.Wood, Stone = structure ? (int)Math.Round(d.Stone * f) : d.Stone,
        Metal = structure ? (int)Math.Round(d.Metal * f) : d.Metal, Explosion = structure ? (int)Math.Round(d.Explosion * f) : d.Explosion,
    };

    /// <summary>Whether the twin changes what its delivery is or does (it then gets one of its own).</summary>
    private static bool ChangesDelivery(EternalSpell e) =>
        e.Delivery is { Count: > 0 } || e.OnCast is { Count: > 0 } || e.OnHit is { Count: > 0 } || e.OnImpact is { Count: > 0 } || e.OnStart is { Count: > 0 };

    /// <summary>The spell's delivery with the twin's numbers and extra effects.</summary>
    internal static IDeliveryBlock EternalDelivery(BlockContext ctx, IDeliveryBlock d, EternalSpell e)
    {
        // field names are case-insensitive: the same field twice would change it twice (a factor of the other's number)
        var seen = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (var (field, value) in e.Delivery ?? new Dictionary<string, EternalValue>())
        {
            var path = $"eternal.delivery.{field}";
            if (string.IsNullOrWhiteSpace(field)) throw new BlockError(ctx.Block, "eternal.delivery", "a field with no name");
            if (!seen.TryAdd(field, field)) throw new BlockError(ctx.Block, path, $"the same field as \"{seen[field]}\": give it once");
            if (value == null) throw new BlockError(ctx.Block, path, "give a number of its own or { \"mul\": factor }");
            d = (IDeliveryBlock)SetNumber(ctx, d, field.Split('.'), 0, value, path);
        }
        if (e.OnHit is { Count: > 0 } hit)
            d = d switch
            {
                ProjectileBlock p => p with { OnHit = [.. p.OnHit ?? [], .. hit] },
                SelfBlock s => s with { Effects = [.. s.Effects, .. hit] },
                AroundBlock a => a with { Effects = [.. a.Effects, .. hit] },
                ConeBlock c => c with { Effects = [.. c.Effects, .. hit] },
                BeamBlock b => b with { Effects = [.. b.Effects, .. hit] },
                ZoneBlock z => z with { Effects = [.. z.Effects, .. hit] },
                ChainBlock c => c with { Effects = [.. c.Effects, .. hit] },
                _ => throw new BlockError(ctx.Block, "eternal.onHit", $"the spell's {DeliveryName(d)} delivery reaches nobody itself (a summon spawns): give the summon's template what it does"),
            };
        if (e.OnImpact is { Count: > 0 } impact)
            d = d is ProjectileBlock p ? p with { OnImpact = [.. p.OnImpact ?? [], .. impact] }
                : throw new BlockError(ctx.Block, "eternal.onImpact", $"onImpact is where a projectile stops, and the spell's delivery is a {DeliveryName(d)}: use onHit");
        if (e.OnStart is { Count: > 0 } start)
            d = d is ZoneBlock z ? z with { OnStart = [.. z.OnStart ?? [], .. start] }
                : throw new BlockError(ctx.Block, "eternal.onStart", $"onStart is a zone's first hit, and the spell's delivery is a {DeliveryName(d)}: use onHit");
        return d;
    }

    private static string DeliveryName(IDeliveryBlock d) => d.GetType().Name.Replace("Block", "", StringComparison.Ordinal).ToLowerInvariant();

    private static bool IsNumber(Type t) => (Nullable.GetUnderlyingType(t) ?? t) is var u && (u == typeof(float) || u == typeof(double) || u == typeof(int));

    private static PropertyInfo[] Writable(Type t) =>
        t.GetProperties(BindingFlags.Public | BindingFlags.Instance).Where(p => p.SetMethod is { IsPublic: true } && p.GetIndexParameters().Length == 0).ToArray();

    private static string Camel(string name) => JsonNamingPolicy.CamelCase.ConvertName(name);

    /// <summary>A record with one number changed, by its path of field names (a nested record's: <c>moves.speed</c>): a copy, the original untouched.</summary>
    private static object SetNumber(BlockContext ctx, object target, string[] parts, int i, EternalValue v, string path)
    {
        var t = target.GetType();
        var props = Writable(t);
        var prop = props.FirstOrDefault(p => string.Equals(p.Name, parts[i], StringComparison.OrdinalIgnoreCase));
        string Numbers() => string.Join(", ", props.Where(p => IsNumber(p.PropertyType)).Select(p => Camel(p.Name)));
        var what = i == 0 ? $"the spell's {DeliveryName((IDeliveryBlock)target)} delivery" : $"{string.Join('.', parts[..i])}";
        if (prop == null) throw new BlockError(ctx.Block, path, $"{what} has no field \"{parts[i]}\"; its numbers are {Numbers()}");
        var clone = t.GetMethod("<Clone>$") ?? throw new BlockError(ctx.Block, path, $"{what} can't be changed by field");
        var copy = clone.Invoke(target, null)!;
        if (i < parts.Length - 1)
        {
            var inner = prop.GetValue(target);
            if (inner == null) throw new BlockError(ctx.Block, path, $"{what} has no {Camel(prop.Name)}: give the spell's delivery one to change its numbers");
            if (inner.GetType().GetMethod("<Clone>$") == null || IsNumber(inner.GetType()))
                throw new BlockError(ctx.Block, path, $"{Camel(prop.Name)} has no fields to change");
            prop.SetValue(copy, SetNumber(ctx, inner, parts, i + 1, v, path));
            return copy;
        }
        if (!IsNumber(prop.PropertyType)) throw new BlockError(ctx.Block, path, $"{Camel(prop.Name)} is no number; the numbers of {what} are {Numbers()}");
        var was = prop.GetValue(target) is { } o ? Convert.ToDouble(o, System.Globalization.CultureInfo.InvariantCulture) : (double?)null;
        var now = EternalNumber(ctx, v, was, path, $"the spell's {Camel(prop.Name)} has no value");
        var type = Nullable.GetUnderlyingType(prop.PropertyType) ?? prop.PropertyType;
        object boxed = type == typeof(int) ? (object)Whole(ctx, v, now, path) : type == typeof(float) ? (object)(float)now : now;
        prop.SetValue(copy, boxed);
        return copy;
    }

    /// <summary>The twin's recipe: the game's rule for its eternals (20 of the spell at the spell's recipe's station, none without one), or the
    /// twin's own (<see cref="EternalRecipe.Needs"/> in place of the 20, <see cref="EternalRecipe.Extra"/> on top). The spell's own block name
    /// (or <c>&lt;mod&gt;:&lt;name&gt;</c>) is its item, <c>&lt;mod&gt;.&lt;name&gt;</c>: the spell is being compiled, so a lookup by name would
    /// find the spell itself ("refers back to itself").</summary>
    private static RecipeBlock? EternalRecipeOf(BlockContext ctx, SpellBlock s, EternalSpell e, string mod, string name)
    {
        var spellItem = new ItemRef($"{mod}.{name}");
        var twin = e.Recipe;
        if (twin == null)
            return s.Recipe is { } plain ? new RecipeBlock { Station = plain.Station, Needs = new Dictionary<ItemRef, int> { [spellItem] = EternalSpell.RecipeCount } } : null;
        // as a block name is looked up (BlockContext.Find): exactly, so "Ember" is still the game's item of that name
        ItemRef Own(ItemRef r) => r.Value == name || r.Value == $"{mod}:{name}" ? spellItem : r;
        var needs = new Dictionary<ItemRef, int>();
        void Put(ItemRef what, int count, string field)
        {
            if (string.IsNullOrWhiteSpace(what.Value)) throw new BlockError(ctx.Block, $"eternal.recipe.{field}", "an item with no name");
            if (count < 1) throw new BlockError(ctx.Block, $"eternal.recipe.{field}[{what}]", $"{count} is less than 1");
            var k = Own(what);
            needs[k] = needs.TryGetValue(k, out var have) ? have + count : count;
        }
        foreach (var (what, count) in twin.Needs ?? new Dictionary<ItemRef, int> { [spellItem] = EternalSpell.RecipeCount }) Put(what, count, "needs");
        foreach (var (what, count) in twin.Extra ?? new Dictionary<ItemRef, int>()) Put(what, count, "extra");
        return new RecipeBlock
        {
            Station = twin.Station ?? s.Recipe?.Station ?? Stations.Hand, Makes = twin.Makes, Needs = needs,
            Seconds = twin.Seconds, Sheltered = twin.Sheltered, Comfort = twin.Comfort,
        };
    }

    /// <summary>An error in the twin's own delivery, named where the author wrote it: an effect appended after the spell's is the twin's
    /// <c>onHit</c>/<c>onImpact</c>/<c>onStart</c>/<c>onCast</c> at its own index.</summary>
    private static BlockError EternalError(BlockError err, SpellBlock s, EternalSpell e)
    {
        var field = err.Field ?? "";
        var d = s.Delivery;
        (string Prefix, int Before, string Field)[] lists =
        [
            ("eternal.delivery.onHit[", d is ProjectileBlock p1 ? p1.OnHit?.Count ?? 0 : 0, "eternal.onHit"),
            ("eternal.delivery.effects[", d switch { SelfBlock x => x.Effects.Count, AroundBlock x => x.Effects.Count, ConeBlock x => x.Effects.Count, BeamBlock x => x.Effects.Count,
                ZoneBlock x => x.Effects.Count, ChainBlock x => x.Effects.Count, _ => 0 }, "eternal.onHit"),
            ("eternal.delivery.onImpact[", d is ProjectileBlock p2 ? p2.OnImpact?.Count ?? 0 : 0, "eternal.onImpact"),
            ("eternal.delivery.onStart[", d is ZoneBlock z ? z.OnStart?.Count ?? 0 : 0, "eternal.onStart"),
            ("eternal.onCast[", s.OnCast?.Count ?? 0, "eternal.onCast"),
        ];
        foreach (var (prefix, before, own) in lists)
        {
            if (!field.StartsWith(prefix, StringComparison.Ordinal)) continue;
            var close = field.IndexOf(']', prefix.Length);
            if (close < 0 || !int.TryParse(field.AsSpan(prefix.Length, close - prefix.Length), out var index) || index < before) break;
            return new BlockError(err.Block, $"{own}[{index - before}]{field[(close + 1)..]}", err.Problem);
        }
        return err;
    }
}

// a number, or { "mul": 1.5 }
internal sealed class EternalValueConverter : JsonConverter<EternalValue>
{
    public override EternalValue? Read(ref Utf8JsonReader r, Type t, JsonSerializerOptions o)
    {
        if (r.TokenType == JsonTokenType.Number) return new EternalValue { Value = r.GetDouble() };
        if (r.TokenType != JsonTokenType.StartObject) throw new JsonException("takes a number, or { \"mul\": factor }");
        using var doc = JsonDocument.ParseValue(ref r);
        return new EternalValue { Mul = EternalDamageConverter.MulOf(doc.RootElement) ?? throw new JsonException("takes a number, or { \"mul\": factor }") };
    }

    public override void Write(Utf8JsonWriter w, EternalValue v, JsonSerializerOptions o)
    {
        if (v.Mul is { } mul)
        {
            w.WriteStartObject();
            w.WriteNumber("mul", mul);
            w.WriteEndObject();
        }
        else w.WriteNumberValue(v.Value ?? 0);
    }
}

// a damage ({ "fire": 60 }), an amount (a number), or { "mul": 1.5 }
internal sealed class EternalDamageConverter : JsonConverter<EternalDamage>
{
    /// <summary>The factor of <c>{ "mul": x }</c>; null for another object. A mul beside other fields is an error.</summary>
    internal static double? MulOf(JsonElement e)
    {
        if (e.ValueKind != JsonValueKind.Object || !e.TryGetProperty("mul", out var mul)) return null;
        foreach (var p in e.EnumerateObject())
            if (p.Name != "mul" && p.Name != "comment") throw new JsonException($"\"{p.Name}\": mul stands alone ({{ \"mul\": 1.5 }})");
        return mul.ValueKind == JsonValueKind.Number ? mul.GetDouble() : throw new JsonException("mul takes a number");
    }

    public override EternalDamage? Read(ref Utf8JsonReader r, Type t, JsonSerializerOptions o)
    {
        if (r.TokenType == JsonTokenType.Number) return new EternalDamage { Amount = r.GetDouble() };
        if (r.TokenType != JsonTokenType.StartObject) throw new JsonException("takes a damage ({ \"fire\": 60 }), an amount (a number) or { \"mul\": factor }");
        using var doc = JsonDocument.ParseValue(ref r);
        if (MulOf(doc.RootElement) is { } mul) return new EternalDamage { Mul = mul };
        return new EternalDamage { Kinds = doc.RootElement.Deserialize<DamageBlock>(o) };
    }

    public override void Write(Utf8JsonWriter w, EternalDamage v, JsonSerializerOptions o)
    {
        if (v.Kinds is { } kinds) JsonSerializer.Serialize(w, kinds, o);
        else if (v.Mul is { } mul)
        {
            w.WriteStartObject();
            w.WriteNumber("mul", mul);
            w.WriteEndObject();
        }
        else w.WriteNumberValue(v.Amount ?? 0);
    }
}
