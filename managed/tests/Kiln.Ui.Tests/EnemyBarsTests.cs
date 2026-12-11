// SPDX-License-Identifier: MIT
// Ui.EnemyBars without the game: native C ABI struct layouts, UTF-8 reason encoding, snapshot mapping, argument guards,
// and public API surface attributes.
using System.Numerics;
using System.Reflection;
using Xunit;

namespace Kiln.EnemyBarsTests;

public sealed unsafe class EnemyBarsTests
{
    // Note: other tests in Kiln.Ui.Tests declare `namespace Kiln.Ui.Tests`, which hides the static class `Kiln.Ui`.
    private static Type EnemyBarsType =>
        typeof(EnemyBarSnapshot).Assembly.GetType("Kiln.Ui+EnemyBars", throwOnError: true)!;

    [Fact]
    public void AbiStructLayoutsMatchC11()
    {
        Assert.Equal(56, sizeof(EnemyBarsNative.NativeSnapshot));
        Assert.Equal(192, sizeof(EnemyBarsNative.NativeStatus));
        Assert.Equal(72, sizeof(EnemyBarsNative.Table));
    }

    // kiln.ui.enemybars returns KilnResult codes (positive); EnemyBars once compared with -3 and -5, so "mod is unloading"
    // never fired and a revoked owner read as "unavailable".
    [Fact]
    public void ResultCodesAreTheCoresKilnResult()
    {
        var codes = KilnResultCodes();
        Assert.Equal(0, EnemyBarsNative.Ok);
        Assert.Equal(codes["KILN_ERR_INVALID_ARGUMENT"], EnemyBarsNative.InvalidArgument);
        Assert.Equal(codes["KILN_ERR_NOT_FOUND"], EnemyBarsNative.NotFound);
        Assert.Equal(codes["KILN_ERR_UNAVAILABLE"], EnemyBarsNative.Unavailable);
        Assert.Equal(codes["KILN_ERR_REVOKED"], EnemyBarsNative.Revoked);
        Assert.Equal(codes["KILN_ERR_UNAVAILABLE"], PlayerBarsNative.Unavailable);
        Assert.Equal(codes["KILN_ERR_REVOKED"], PlayerBarsNative.Revoked);
    }

    internal static Dictionary<string, int> KilnResultCodes([System.Runtime.CompilerServices.CallerFilePath] string source = "")
    {
        var d = Path.GetDirectoryName(source);
        while (d is not null && !File.Exists(Path.Combine(d, "VERSION"))) d = Path.GetDirectoryName(d);
        Assert.NotNull(d);
        var header = File.ReadAllText(Path.Combine(d!, "native", "core", "abi", "kiln_api.h"));
        var codes = new Dictionary<string, int>();
        foreach (System.Text.RegularExpressions.Match m in
                 System.Text.RegularExpressions.Regex.Matches(header, @"\b(KILN_(?:OK|ERR_[A-Z_]+))\s*=\s*(\d+)\s*,"))
            codes.TryAdd(m.Groups[1].Value, int.Parse(m.Groups[2].Value, System.Globalization.CultureInfo.InvariantCulture));
        Assert.Equal(0, codes["KILN_OK"]);
        return codes;
    }

    [Fact]
    public void WriteUtf8TruncatesSafelyWithoutSplittingCodepoints()
    {
        Span<byte> buf = stackalloc byte[EnemyBarsNative.ReasonMax];
        var tooLong = new string('x', EnemyBarsNative.ReasonMax + 20);
        var len = EnemyBarsNative.WriteUtf8(tooLong, buf);
        Assert.Equal((uint)(EnemyBarsNative.ReasonMax - 1), len);
        Assert.Equal((byte)0, buf[(int)len]);

        Span<byte> small = stackalloc byte[5]; // max 4 UTF-8 bytes + NUL
        len = EnemyBarsNative.WriteUtf8("ab\u00e4\u00e4", small);
        Assert.Equal(4u, len);
        Assert.Equal((byte)0, small[(int)len]);
        Assert.Equal("ab\u00e4", System.Text.Encoding.UTF8.GetString(small[..(int)len]));

        Span<byte> midSplit = stackalloc byte[4]; // max 3 bytes: cuts inside second multi-byte char
        len = EnemyBarsNative.WriteUtf8("ab\u00e4", midSplit);
        Assert.Equal(2u, len);
        Assert.Equal("ab", System.Text.Encoding.UTF8.GetString(midSplit[..(int)len]));

        len = EnemyBarsNative.WriteUtf8("ab\0cd", buf);
        Assert.Equal(4u, len);
        Assert.Equal("abcd", System.Text.Encoding.UTF8.GetString(buf[..(int)len]));
    }

    [Fact]
    public void SnapshotFromNativeMapsFlagsCoordinatesAndDisplayName()
    {
        var raw = new EnemyBarsNative.NativeSnapshot
        {
            Size = (uint)sizeof(EnemyBarsNative.NativeSnapshot),
            SnapshotFlags = EnemyBarsNative.SnapHiddenByMod | EnemyBarsNative.SnapHostile | EnemyBarsNative.SnapClamped,
            Entity = 4242u,
            Kind = (uint)EnemyBarKind.Wildlife,
            Health = 180,
            MaxHealth = 250,
            Level = 14u,
            Reserved0 = 0,
            ScreenX = 812.5f,
            ScreenY = 390.25f,
            CanvasX = 540.0f,
            CanvasY = 260.0f,
            Alpha = 0.85f,
            Scale = 1.25f,
        };

        var snap = EnemyBarSnapshot.FromNative(in raw);
        Assert.Equal(new EntityId(4242u), snap.Entity);
        Assert.Equal(EnemyBarKind.Wildlife, snap.Kind);
        Assert.Equal(180, snap.Health);
        Assert.Equal(250, snap.MaxHealth);
        Assert.Equal(14, snap.Level);
        Assert.Equal(new Vector2(812.5f, 390.25f), snap.ScreenPosition);
        Assert.Equal(new Vector2(540.0f, 260.0f), snap.CanvasPosition);
        Assert.Equal(0.85f, snap.Alpha);
        Assert.Equal(1.25f, snap.Scale);
        Assert.True(snap.IsHiddenByMod);
        Assert.False(snap.IsHiddenByGame);
        Assert.False(snap.IsVisible);
        Assert.True(snap.IsHostile);
        Assert.True(snap.IsClamped);
        Assert.False(string.IsNullOrEmpty(snap.DisplayName));
        Assert.Contains("4242", snap.DisplayName);
        Assert.Contains("180/250", snap.DisplayName);

        var highLevel = raw;
        highLevel.Level = uint.MaxValue;
        Assert.Equal(int.MaxValue, EnemyBarSnapshot.FromNative(in highLevel).Level);
    }

    [Fact]
    public void PublicSurfaceExposesCapabilityGuardsAndArgumentChecks()
    {
        var t = EnemyBarsType;
        var cap = (string)t.GetField("Capability", BindingFlags.Public | BindingFlags.Static)!.GetRawConstantValue()!;
        Assert.Equal("ui.enemy_bars", cap);
        Assert.Equal("kiln.ui.enemybars", EnemyBarsNative.Service);
        Assert.Equal(1u, EnemyBarsNative.Version);
        Assert.True(Attribute.IsDefined(t, typeof(ClientOnlyAttribute)));

        var avail = t.GetProperty("Available", BindingFlags.Public | BindingFlags.Static)!;
        var guard = (CapabilityGuardAttribute?)Attribute.GetCustomAttribute(avail, typeof(CapabilityGuardAttribute));
        Assert.NotNull(guard);
        Assert.Equal([cap], guard.Rows);

        var hide = t.GetMethod("Hide", BindingFlags.Public | BindingFlags.Static)!;
        var req = (RequiresCapabilityAttribute?)Attribute.GetCustomAttribute(hide, typeof(RequiresCapabilityAttribute));
        Assert.NotNull(req);
        Assert.Equal(cap, req.Name);

        Assert.False((bool)avail.GetValue(null)!);
        var reason = (string)t.GetProperty("UnavailableReason", BindingFlags.Public | BindingFlags.Static)!.GetValue(null)!;
        Assert.False(string.IsNullOrEmpty(reason));

        var hiddenProp = t.GetProperty("Hidden", BindingFlags.Public | BindingFlags.Static)!;
        Assert.False((bool)hiddenProp.GetValue(null)!);

        var isHidden = t.GetMethod("IsHidden", BindingFlags.Public | BindingFlags.Static)!;
        Assert.False((bool)isHidden.Invoke(null, [new EntityId(10)])!);

        var live = (IReadOnlyList<EnemyBarSnapshot>)t.GetProperty("Live", BindingFlags.Public | BindingFlags.Static)!.GetValue(null)!;
        Assert.Empty(live);

        var copyLive = t.GetMethod("CopyLive", BindingFlags.Public | BindingFlags.Static)!;
        var dest = new List<EnemyBarSnapshot>();
        Assert.Equal(0ul, (ulong)copyLive.Invoke(null, [dest])!);
        Assert.Empty(dest);

        var tryGet = t.GetMethod("TryGetAnchor", BindingFlags.Public | BindingFlags.Static)!;
        object?[] args = [new EntityId(10), null];
        Assert.False((bool)tryGet.Invoke(null, args)!);
        Assert.Null(args[1]);
        object?[] noneArgs = [EntityId.None, null];
        Assert.False((bool)tryGet.Invoke(null, noneArgs)!);

        var show = t.GetMethod("Show", BindingFlags.Public | BindingFlags.Static)!;
        var clear = t.GetMethod("ClearHidden", BindingFlags.Public | BindingFlags.Static)!;

        Assert.Throws<ArgumentException>(() => { try { hide.Invoke(null, [EntityId.None]); } catch (TargetInvocationException ex) { throw ex.InnerException!; } });
        Assert.Throws<ArgumentException>(() => { try { show.Invoke(null, [EntityId.None]); } catch (TargetInvocationException ex) { throw ex.InnerException!; } });
        Assert.Throws<ArgumentNullException>(() => { try { copyLive.Invoke(null, [null!]); } catch (TargetInvocationException ex) { throw ex.InnerException!; } });
        Assert.Throws<KilnUnavailableException>(() => { try { hide.Invoke(null, [new EntityId(1)]); } catch (TargetInvocationException ex) { throw ex.InnerException!; } });
        Assert.Throws<KilnUnavailableException>(() => { try { hiddenProp.SetValue(null, true); } catch (TargetInvocationException ex) { throw ex.InnerException!; } });

        // Safe no-ops when unavailable.
        hiddenProp.SetValue(null, false);
        show.Invoke(null, [new EntityId(1)]);
        clear.Invoke(null, null);
    }
}
