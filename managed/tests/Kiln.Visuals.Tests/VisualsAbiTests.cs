// SPDX-License-Identifier: MIT
// Pins Kiln.Visuals managed ABI structs and constants to native/core/abi/services/kiln_visuals.h.
using System.Reflection;
using System.Text.RegularExpressions;
using Kiln;
using Xunit;

namespace VisualsTests;

public sealed unsafe class VisualsAbiTests
{
    private static string HeaderText()
    {
        var repo = typeof(VisualsAbiTests).Assembly
            .GetCustomAttributes<AssemblyMetadataAttribute>()
            .Single(a => a.Key == "KilnRepository").Value!;
        var path = Path.Combine(repo, "native", "core", "abi", "services", "kiln_visuals.h");
        Assert.True(File.Exists(path), $"missing header {path}");
        return File.ReadAllText(path);
    }

    [Fact]
    public void Struct_sizes_match_c_abi_header_v1()
    {
        var header = HeaderText();
        Assert.Contains("sizeof(KilnVisualOverride) == 32", header);
        Assert.Contains("sizeof(KilnVisualsStatus) == 148", header);
        Assert.Contains("sizeof(KilnVisualsApi) == 64", header);

        Assert.Equal(32, sizeof(VisualsNative.OverrideEntry));
        Assert.Equal(148, sizeof(VisualsNative.StatusData));
        Assert.Equal(64, sizeof(VisualsNative.Table));
    }

    [Fact]
    public void Enums_and_constants_match_c_abi_header_v1()
    {
        var header = HeaderText();
        Assert.Contains("#define KILN_VISUALS_SERVICE \"kiln.visuals\"", header);
        Assert.Contains("#define KILN_VISUALS_VERSION 1u", header);

        Assert.Equal("kiln.visuals", VisualsNative.Service);
        Assert.Equal(1u, VisualsNative.Version);
        Assert.Equal(8, VisualsNative.SlotCount);

        static int EnumVal(string text, string name)
        {
            var m = Regex.Match(text, $@"\b{Regex.Escape(name)}\s*=\s*(?:1u\s*<<\s*(\d+)|(\d+))");
            Assert.True(m.Success, $"missing {name} in kiln_visuals.h");
            return m.Groups[1].Success ? 1 << int.Parse(m.Groups[1].Value) : int.Parse(m.Groups[2].Value);
        }

        Assert.Equal((int)VisualSlot.Head, EnumVal(header, "KILN_VISUAL_HEAD"));
        Assert.Equal((int)VisualSlot.UpperBody, EnumVal(header, "KILN_VISUAL_UPPER_BODY"));
        Assert.Equal((int)VisualSlot.Arms, EnumVal(header, "KILN_VISUAL_ARMS"));
        Assert.Equal((int)VisualSlot.LowerBody, EnumVal(header, "KILN_VISUAL_LOWER_BODY"));
        Assert.Equal((int)VisualSlot.Feet, EnumVal(header, "KILN_VISUAL_FEET"));
        Assert.Equal((int)VisualSlot.Shield, EnumVal(header, "KILN_VISUAL_SHIELD"));
        Assert.Equal((int)VisualSlot.MainHand, EnumVal(header, "KILN_VISUAL_MAIN_HAND"));
        Assert.Equal((int)VisualSlot.Glider, EnumVal(header, "KILN_VISUAL_GLIDER"));
        Assert.Equal(VisualsNative.SlotCount, EnumVal(header, "KILN_VISUAL_SLOT_COUNT"));

        Assert.Equal((int)VisualsNative.ModeNone, EnumVal(header, "KILN_VISUAL_NONE"));
        Assert.Equal((int)VisualsNative.ModeItem, EnumVal(header, "KILN_VISUAL_ITEM"));
        Assert.Equal((int)VisualsNative.ModeHide, EnumVal(header, "KILN_VISUAL_HIDE"));

        Assert.Equal((int)VisualOverrideFlags.None, EnumVal(header, "KILN_VISUAL_FLAG_NONE"));
        Assert.Equal((int)VisualOverrideFlags.ApplyWhenEmpty, EnumVal(header, "KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY"));
        Assert.Equal((int)VisualsNative.FlagOverrideDye, EnumVal(header, "KILN_VISUAL_FLAG_OVERRIDE_DYE"));
        Assert.Equal((int)VisualOverrideFlags.ClearDye, EnumVal(header, "KILN_VISUAL_FLAG_CLEAR_DYE"));
        Assert.Equal((int)VisualOverrideFlags.PreserveAnimationSets, EnumVal(header, "KILN_VISUAL_FLAG_PRESERVE_ANIM_SETS"));
        Assert.Equal((int)VisualsNative.FlagLocalPreview, EnumVal(header, "KILN_VISUAL_FLAG_LOCAL_PREVIEW"));
    }
}
