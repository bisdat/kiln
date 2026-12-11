// SPDX-License-Identifier: MIT
namespace Kiln;

/// <summary>
/// The names of kiln.content's new items for <see cref="Items.DisplayName"/>: Kiln.Content's <c>ContentNames.NameOf(uint id,
/// string language)</c>, found by reflection (Kiln.Content compiles against Kiln.Items, not the other way round), as
/// Kiln.Api finds Kiln.Ui's <c>GameLanguage</c>. Absent (no Kiln.Content beside this assembly): no new items' names.
/// </summary>
internal static class DefinedNames
{
    /// <summary>Tests: what Kiln.Content would answer.</summary>
    internal static Func<uint, string, string?>? Override;

    private static Func<uint, string, string?>? _content;
    private static int _tried;

    public static string? Of(uint id, string language)
    {
        if (Override is { } o) return o(id, language);
        if (Interlocked.Exchange(ref _tried, 1) == 0)
        {
            try
            {
                var m = Type.GetType("Kiln.ContentNames, Kiln.Content")?.GetMethod("NameOf",
                    System.Reflection.BindingFlags.Static | System.Reflection.BindingFlags.Public | System.Reflection.BindingFlags.NonPublic,
                    [typeof(uint), typeof(string)]);
                if (m != null) Volatile.Write(ref _content, m.CreateDelegate<Func<uint, string, string?>>());
            }
            catch (Exception e) when (e is TypeLoadException or System.IO.FileNotFoundException or System.IO.FileLoadException or ArgumentException
                                           or MemberAccessException)
            {
                Backend.Current.Log(0, LogLevel.Debug, $"Kiln.Items: new items' names are not available: {e.Message}");
            }
        }
        return Volatile.Read(ref _content) is { } f ? f(id, language) : null;
    }

    /// <summary>Tests: what Kiln.Content would answer for a description.</summary>
    internal static Func<uint, string, string?>? DescriptionOverride;

    private static Func<uint, string, string?>? _descriptions;
    private static int _descriptionsTried;

    /// <summary>A new item's description in a language (Kiln.Content's <c>ContentNames.DescriptionOf</c>, since
    /// 0.2.0-dev.31.13), or null.</summary>
    public static string? DescriptionOf(uint id, string language)
    {
        if (DescriptionOverride is { } o) return o(id, language);
        if (Interlocked.Exchange(ref _descriptionsTried, 1) == 0)
        {
            try
            {
                var m = Type.GetType("Kiln.ContentNames, Kiln.Content")?.GetMethod("DescriptionOf",
                    System.Reflection.BindingFlags.Static | System.Reflection.BindingFlags.Public | System.Reflection.BindingFlags.NonPublic,
                    [typeof(uint), typeof(string)]);
                if (m != null) Volatile.Write(ref _descriptions, m.CreateDelegate<Func<uint, string, string?>>());
            }
            catch (Exception e) when (e is TypeLoadException or System.IO.FileNotFoundException or System.IO.FileLoadException or ArgumentException
                                           or MemberAccessException)
            {
                Backend.Current.Log(0, LogLevel.Debug, $"Kiln.Items: new items' descriptions are not available: {e.Message}");
            }
        }
        return Volatile.Read(ref _descriptions) is { } f ? f(id, language) : null;
    }

    /// <summary>Tests: what Kiln.Content would answer for a new item's GUID.</summary>
    internal static Func<uint, Guid?>? GuidOverride;

    private static Func<uint, Guid?>? _guids;
    private static int _guidsTried;

    /// <summary>A new item's GUID, the GUID of its ItemInfo resource (Kiln.Content's <c>ContentNames.GuidOf</c>, since
    /// 0.2.0-dev.32.1: ShownItems reads its flags on a client), or null. Never waits.</summary>
    public static Guid? GuidOf(uint id)
    {
        if (GuidOverride is { } o) return o(id);
        if (Interlocked.Exchange(ref _guidsTried, 1) == 0)
        {
            try
            {
                var m = Type.GetType("Kiln.ContentNames, Kiln.Content")?.GetMethod("GuidOf",
                    System.Reflection.BindingFlags.Static | System.Reflection.BindingFlags.Public | System.Reflection.BindingFlags.NonPublic,
                    [typeof(uint)]);
                if (m != null) Volatile.Write(ref _guids, m.CreateDelegate<Func<uint, Guid?>>());
            }
            catch (Exception e) when (e is TypeLoadException or System.IO.FileNotFoundException or System.IO.FileLoadException or ArgumentException
                                           or MemberAccessException)
            {
                Backend.Current.Log(0, LogLevel.Debug, $"Kiln.Items: new items' GUIDs are not available: {e.Message}");
            }
        }
        return Volatile.Read(ref _guids) is { } f ? f(id) : null;
    }

    /// <summary>Tests: what Kiln.Content would answer for a new item's root base.</summary>
    internal static Func<uint, uint?>? RootBaseOverride;

    private static Func<uint, uint?>? _roots;
    private static int _rootsTried;

    /// <summary>A new item's root base, the game item at the end of its BaseOn chain (Kiln.Content's
    /// <c>ContentNames.RootBaseOf</c>, since 0.2.0-dev.32.9: ShownItems shows a copy of a building tool as itself), or null.
    /// Never waits.</summary>
    public static uint? RootBaseOf(uint id)
    {
        if (RootBaseOverride is { } o) return o(id);
        if (Interlocked.Exchange(ref _rootsTried, 1) == 0)
        {
            try
            {
                var m = Type.GetType("Kiln.ContentNames, Kiln.Content")?.GetMethod("RootBaseOf",
                    System.Reflection.BindingFlags.Static | System.Reflection.BindingFlags.Public | System.Reflection.BindingFlags.NonPublic,
                    [typeof(uint)]);
                if (m != null) Volatile.Write(ref _roots, m.CreateDelegate<Func<uint, uint?>>());
            }
            catch (Exception e) when (e is TypeLoadException or System.IO.FileNotFoundException or System.IO.FileLoadException or ArgumentException
                                           or MemberAccessException)
            {
                Backend.Current.Log(0, LogLevel.Debug, $"Kiln.Items: new items' root bases are not available: {e.Message}");
            }
        }
        return Volatile.Read(ref _roots) is { } f ? f(id) : null;
    }

    /// <summary>Tests: what Kiln.Content would answer for a registry add's Kiln id.</summary>
    internal static Func<string, uint?>? RegistryItemOverride;

    private static Func<string, uint?>? _registryItems;
    private static int _registryItemsTried;

    /// <summary>The item a registry add made under a mod's Kiln id (Kiln.Content's <c>ContentNames.ItemOfRegistryId</c>, since
    /// 0.2.0-dev.32.37: the items registry's names), or null. Never waits.</summary>
    public static uint? ItemOfRegistryId(string kilnId)
    {
        if (RegistryItemOverride is { } o) return o(kilnId);
        if (Interlocked.Exchange(ref _registryItemsTried, 1) == 0)
        {
            try
            {
                var m = Type.GetType("Kiln.ContentNames, Kiln.Content")?.GetMethod("ItemOfRegistryId",
                    System.Reflection.BindingFlags.Static | System.Reflection.BindingFlags.Public | System.Reflection.BindingFlags.NonPublic,
                    [typeof(string)]);
                if (m != null) Volatile.Write(ref _registryItems, m.CreateDelegate<Func<string, uint?>>());
            }
            catch (Exception e) when (e is TypeLoadException or System.IO.FileNotFoundException or System.IO.FileLoadException or ArgumentException
                                           or MemberAccessException)
            {
                Backend.Current.Log(0, LogLevel.Debug, $"Kiln.Items: registry-added items' ids are not available: {e.Message}");
            }
        }
        return Volatile.Read(ref _registryItems) is { } f ? f(kilnId) : null;
    }

    internal static void ResetForTests()
    {
        RegistryItemOverride = null;
        _registryItems = null;
        _registryItemsTried = 0;
        RootBaseOverride = null;
        _roots = null;
        _rootsTried = 0;
        GuidOverride = null;
        _guids = null;
        _guidsTried = 0;
        Override = null;
        _content = null;
        _tried = 0;
        DescriptionOverride = null;
        _descriptions = null;
        _descriptionsTried = 0;
    }
}
