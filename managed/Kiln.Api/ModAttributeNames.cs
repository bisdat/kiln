// SPDX-License-Identifier: MIT
// Mods' own attributes (Kiln.Combat's Attributes.Define, since 0.2.0-dev.32.37) name themselves to Kiln.Api here, so an
// AttributeId of a mod attribute has its DisplayName everywhere (a Stat, a tooltip row, a log line) without Kiln.Api
// knowing Kiln.Combat. Kiln.Combat sets Resolver once; nothing else does.
namespace Kiln;

internal static class ModAttributeNames
{
    /// <summary>(id, language) to the mod attribute's display name and its source; null: not a mod attribute.</summary>
    internal static Func<uint, string?, (string Name, DisplayNameSource Source)?>? Resolver;

    internal static (string Name, DisplayNameSource Source)? Find(uint id, string? language)
    {
        var r = Resolver;
        if (r is null || id == 0) return null;
        try
        {
            return r(id, language);
        }
        catch (Exception)
        {
            return null;  // a name is never worth an exception in a getter
        }
    }
}
