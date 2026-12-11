// SPDX-License-Identifier: MIT
// Kiln.Color: one RGBA colour for every service (UI, VFX tints, outlines, visuals). Moved from Kiln.Ui in 0.2.0-dev.32.37; Kiln.Ui forwards it.
namespace Kiln;

/// <summary>An RGBA colour. In Kiln.Api since 0.2.0-dev.32.37 (it was Kiln.Ui's): any API takes it with no service of its own
/// (<c>VfxCarried.Tint</c> asked for the Ui service only for it, KILN108). Kiln.Ui forwards the type, so a mod built against the
/// older Kiln.Ui still binds, and code that names <c>Kiln.Color</c> is unchanged.</summary>
/// <param name="R">Red, 0 to 255.</param>
/// <param name="G">Green, 0 to 255.</param>
/// <param name="B">Blue, 0 to 255.</param>
/// <param name="A">Alpha (opacity), 0 to 255. Default 255.</param>
public readonly record struct Color(byte R, byte G, byte B, byte A = 255)
{
    /// <summary>The colour packed as <c>0xRRGGBBAA</c>.</summary>
    public uint Rgba => ((uint)R << 24) | ((uint)G << 16) | ((uint)B << 8) | A;
    /// <summary>The colour from a value packed as <c>0xRRGGBBAA</c> (<see cref="Rgba"/>).</summary>
    public static Color FromRgba(uint rgba) => new((byte)(rgba >> 24), (byte)(rgba >> 16), (byte)(rgba >> 8), (byte)rgba);
    /// <summary>The same colour with alpha <paramref name="a"/> (0 to 255).</summary>
    public Color WithAlpha(byte a) => this with { A = a };
    /// <summary>White.</summary>
    public static readonly Color White = new(255, 255, 255);
    /// <summary>Black.</summary>
    public static readonly Color Black = new(0, 0, 0);
    /// <summary>A light grey.</summary>
    public static readonly Color Gray = new(160, 160, 160);
    /// <summary>A soft red.</summary>
    public static readonly Color Red = new(235, 80, 70);
    /// <summary>A soft green.</summary>
    public static readonly Color Green = new(110, 210, 110);
    /// <summary>A soft yellow.</summary>
    public static readonly Color Yellow = new(240, 210, 90);
    /// <summary>An orange.</summary>
    public static readonly Color Orange = new(255, 150, 60);
    /// <summary>A light cyan.</summary>
    public static readonly Color Cyan = new(90, 210, 230);
}
