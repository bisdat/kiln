// SPDX-License-Identifier: MIT
// The picture at the start of a framed window's title row (GitHub issue 256, since 0.2.0-dev.32.37): kiln.ui.chrome's
// KilnUiChromeWindow.mark (kiln_ui_chrome.h v1; window_skin.cpp draws it, 0: Kiln's own mark). A mod's window shows the
// mod's own icon there by default; a window can show any image, or Kiln's mark again.
using System.Diagnostics.CodeAnalysis;

namespace Kiln;

/// <summary>
/// The picture at the start of the title row of a window or screen in the game's look (<see cref="UiWindowOptions.TitleMark"/>,
/// <see cref="UiScreenOptions.TitleMark"/>): <see cref="OwnerIcon"/> (the default: your mod's own icon, or Kiln's mark when
/// the mod has none), <see cref="KilnMark"/> (Kiln's mark), or any image (<see cref="Of(UiImage)"/>, <see cref="Of(ModIcon)"/>;
/// a <see cref="UiImage"/> converts on its own). It shows only where the window wears the game look's frame with a title row;
/// a window drawn in a theme of its own, Kiln's ember look or the classic look has no mark. Since 0.2.0-dev.32.37.
/// </summary>
/// <example><code>
/// var win = Ui.Window("Weather", Draw, new UiWindowOptions { TitleMark = UiTitleMark.KilnMark });    // Kiln's mark
/// var log = Ui.Window("Log", DrawLog, new UiWindowOptions { TitleMark = Ui.LoadImage("log-mark.png") }); // a picture of yours
/// </code></example>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public sealed class UiTitleMark
{
    private enum Kind { OwnerIcon, Kiln, Image, Icon }

    private readonly Kind _kind;
    private readonly UiImage? _image;
    private readonly ModIcon? _icon;

    private UiTitleMark(Kind kind, UiImage? image = null, ModIcon? icon = null)
    {
        _kind = kind;
        _image = image;
        _icon = icon;
    }

    /// <summary>The default: the window's mod's own icon (its manifest's <c>icon</c>, else <see cref="ModIcons.Convention"/> in
    /// its folder; <see cref="ModIcons.Of"/>) when the mod has one Kiln can read and draw; else Kiln's mark, as for Kiln's own
    /// windows. The engine's default emblem never shows here: a mod without an icon keeps Kiln's mark.</summary>
    public static UiTitleMark OwnerIcon { get; } = new(Kind.OwnerIcon);

    /// <summary>Kiln's own mark, the title row's picture before 0.2.0-dev.32.37: what a mod that has an icon sets to keep it.</summary>
    public static UiTitleMark KilnMark { get; } = new(Kind.Kiln);

    /// <summary>Any image of yours (<see cref="Ui.LoadImage(string)"/>, <see cref="Ui.ItemImage"/>, <see cref="UiGameArt.Image"/>,
    /// another mod's <see cref="ModIcons.Image"/>), fitted into the mark's square. Kiln keeps a reference, it does not own it:
    /// the mark shows while the image lives, and the title row falls back to Kiln's mark once it is disposed (yours) or freed
    /// with its mod. Null: <see cref="KilnMark"/>.</summary>
    public static UiTitleMark Of(UiImage? image) => image is null ? KilnMark : new(Kind.Image, image);

    /// <summary>A mod's picture (<see cref="ModIcons.Of"/>, <see cref="ModIcons.For"/>, <see cref="ModIcons.Default"/>), its image
    /// looked up each frame as <see cref="ModIcons.Image"/> asks: prefer it to <c>Of(ModIcons.Image(icon))</c>, whose image Kiln
    /// may let go when it holds many pictures. A picture the overlay cannot decode shows its engine's emblem.</summary>
    public static UiTitleMark Of(ModIcon icon)
    {
        ArgumentNullException.ThrowIfNull(icon);
        return new(Kind.Icon, icon: icon);
    }

    /// <summary><see cref="Of(UiImage)"/>: <c>TitleMark = Ui.LoadImage("mark.png")</c>; a null image is Kiln's mark.</summary>
    public static implicit operator UiTitleMark(UiImage? image) => Of(image);

    /// <summary>The image this mark draws when it is one (<see cref="Of(UiImage)"/>); null for <see cref="OwnerIcon"/>,
    /// <see cref="KilnMark"/> and <see cref="Of(ModIcon)"/>.</summary>
    public UiImage? Image => _image;

    /// <summary>The mod picture this mark draws when it is one (<see cref="Of(ModIcon)"/>), else null.</summary>
    public ModIcon? Icon => _icon;

    /// <summary>True for <see cref="OwnerIcon"/>.</summary>
    public bool IsOwnerIcon => _kind == Kind.OwnerIcon;

    /// <summary>True for <see cref="KilnMark"/>.</summary>
    public bool IsKilnMark => _kind == Kind.Kiln;

    /// <summary>Readable text: "the mod's icon", "Kiln's mark", "an image", or the picture's (<see cref="ModIcon.ToString"/>).</summary>
    public override string ToString() => _kind switch
    {
        Kind.OwnerIcon => "the mod's icon",
        Kind.Kiln => "Kiln's mark",
        Kind.Image => "an image",
        _ => _icon!.ToString(),
    };

    /// <summary>The kiln.ui image handle for KilnUiChromeWindow.mark this frame (render thread): 0 is Kiln's mark.
    /// <paramref name="ownerIcon"/> caches the owner's own icon for a window (read once: a folder read is no per-frame
    /// work).</summary>
    internal ulong Handle(ModContext? owner, ref OwnerIconCache ownerIcon) => _kind switch
    {
        Kind.Kiln => 0,
        Kind.Image => _image!.Handle,
        Kind.Icon => ModIcons.Texture(_icon!)?.Handle ?? 0,
        _ => ownerIcon.Get(owner) is { } own ? ModIcons.OwnTexture(own)?.Handle ?? 0 : 0,
    };

    /// <summary>A window's or screen's owner icon, read the first time its mark is drawn.</summary>
    internal struct OwnerIconCache
    {
        private bool _read;
        private ModIcon? _icon;

        /// <summary>The owner's own icon; null for Kiln's windows and a mod that shows its engine's emblem.</summary>
        public ModIcon? Get(ModContext? owner)
        {
            if (_read) return _icon;
            _read = true;
            if (owner is null) return null;
            try
            {
                var icon = ModIcons.For("kiln", owner.Info.Directory);
                _icon = icon.IsDefault ? null : icon;
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException)
            {
                _icon = null;  // an unreadable folder: Kiln's mark
            }
            return _icon;
        }
    }
}
