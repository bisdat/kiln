// SPDX-License-Identifier: MIT
// Kiln.Color moved from Kiln.Ui to Kiln.Api (0.2.0-dev.32.37): a mod built against the older Kiln.Ui names it there, and the type forward
// takes it to the one type in Kiln.Api, so every API (UI, VFX tints, visuals) takes the same colour.
using Kiln;
using Xunit;

namespace ColorForward;

public sealed class ColorForwardTests
{
    [Fact]
    public void Kiln_Ui_forwards_Color_to_Kiln_Api()
    {
        Assert.Equal("Kiln.Api", typeof(Color).Assembly.GetName().Name);
        var old = Type.GetType("Kiln.Color, Kiln.Ui", throwOnError: true);  // what a mod built against the older Kiln.Ui asks for
        Assert.Same(typeof(Color), old);
        Assert.Equal(0xEB5046FFu, Color.Red.Rgba);
        Assert.Equal(Color.Red, Color.FromRgba(Color.Red.Rgba));
    }
}
