// SPDX-License-Identifier: MIT
using Xunit;

namespace Kiln.Rules.Tests;

/// <summary>Character flight's look (PlayerRules.FlightPose, since 0.2.0-dev.32.37): the default, how rule sets combine,
/// JSON, and the KILN_RULES_FLIGHT_POSE_* bits both worlds get (only ever with a flight).</summary>
public class FlightPoseTests
{
    private static readonly EntityId P = new(7);
    private static readonly RulesLimits Allowed = RulesLimits.Default with { AllowCharacterFlight = true, AllowNoClip = true };
    private static readonly PlayerRules Flight = new() { CharacterFlight = CharacterFlightMode.Unlimited };

    private static EffectiveRules Combine(params PlayerRules[] sets) =>
        RulesMath.Combine(P, sets.Select(r => ((RuleSet?)null, r)).ToList(), Allowed);

    [Fact]
    public void SupermanIsTheDefaultAndSendsNoPoseBits()
    {
        var r = Combine(Flight);
        Assert.Equal(FlightPose.Superman, r.FlightPose);
        Assert.Equal(FlightPose.Superman, default(FlightPose));
        Assert.Equal(0u, r.Native.Flags & RulesNative.FlightPoseMask);
        Assert.Equal(RulesNative.CharacterFlight, r.Native.Flags & RulesNative.CharacterFlight);
    }

    [Fact]
    public void EachPoseHasItsCAbiBits()
    {
        Assert.Equal(RulesNative.FlightPoseHover, Combine(Flight, new PlayerRules { FlightPose = FlightPose.Hover }).Native.Flags & RulesNative.FlightPoseMask);
        Assert.Equal(RulesNative.FlightPoseNone, Combine(Flight, new PlayerRules { FlightPose = FlightPose.None }).Native.Flags & RulesNative.FlightPoseMask);
        Assert.Equal(0u, Combine(Flight, new PlayerRules { FlightPose = FlightPose.Superman }).Native.Flags & RulesNative.FlightPoseMask);
        // kiln_rules.h KILN_RULES_FLIGHT_POSE_*: bits 26 and 27, clear of every other flag
        Assert.Equal(0xC000000u, RulesNative.FlightPoseMask);
        Assert.Equal(0u, RulesNative.FlightPoseMask & (RulesNative.FlightKey | RulesNative.FlightOn | RulesNative.CharacterFlight |
                                                      RulesNative.NoClip | RulesNative.GlideStrength | RulesNative.MineAny));
    }

    [Fact]
    public void ThePoseRidesOnlyWithAFlight()
    {
        var noFlight = Combine(new PlayerRules { FlightPose = FlightPose.Hover });
        Assert.Equal(FlightPose.Hover, noFlight.FlightPose);
        Assert.Equal(0u, noFlight.Native.Flags);
        Assert.True(noFlight.IsDefault, "a pose without a flight changes nothing");
        var noclip = Combine(new PlayerRules { NoClip = true, FlightPose = FlightPose.Hover });
        Assert.Equal(RulesNative.FlightPoseHover, noclip.Native.Flags & RulesNative.FlightPoseMask);
        var withheld = Combine(Flight, new PlayerRules { FlightPose = FlightPose.None }).Native.WithoutFlight;
        Assert.Equal(0u, withheld.Flags & RulesNative.FlightPoseMask);
        Assert.True(Combine(Flight, new PlayerRules { FlightPose = FlightPose.Hover }).Native.HasPredicted);
    }

    [Fact]
    public void TheRuleSetSetLastWins()
    {
        Assert.Equal(FlightPose.None, Combine(Flight, new PlayerRules { FlightPose = FlightPose.Hover }, new PlayerRules { FlightPose = FlightPose.None }).FlightPose);
        Assert.Equal(FlightPose.Hover, Combine(new PlayerRules { FlightPose = FlightPose.None }, Flight, new PlayerRules { FlightPose = FlightPose.Hover }).FlightPose);
        Assert.Equal(FlightPose.Hover, RulesMath.Pose([FlightPose.Hover, null]));
        Assert.Equal(FlightPose.Superman, RulesMath.Pose([null, null]));
        Assert.Equal(FlightPose.Hover, RulesMath.Pose([FlightPose.Hover, (FlightPose)9]));
    }

    [Fact]
    public void JsonMergeTextAndValidation()
    {
        var r = PlayerRules.FromJson("""{"characterFlight":"Unlimited","flightPose":"Hover"}""");
        Assert.Equal(FlightPose.Hover, r.FlightPose);
        Assert.Contains("\"flightPose\": \"Hover\"", r.ToJson());
        Assert.Equal(FlightPose.None, r.With(new PlayerRules { FlightPose = FlightPose.None }).FlightPose);
        Assert.Equal(FlightPose.Hover, r.With(new PlayerRules()).FlightPose);
        Assert.Empty(r.Problems());
        Assert.Contains(new PlayerRules { FlightPose = (FlightPose)7 }.Problems(), p => p.StartsWith("flightPose"));
        Assert.Contains("pose: Hover", Combine(r).ToString());
        Assert.DoesNotContain("pose:", Combine(Flight).ToString());
    }

    [Fact]
    public void ThePoseGrantsNothingInCreativeMode()
    {
        var flight = CreativeEffects.All.Single(e => e.Name == "character-flight");
        Assert.False(flight.Requested(new PlayerRules { FlightPose = FlightPose.Hover }));
        Assert.True(flight.Requested(new PlayerRules { CharacterFlight = CharacterFlightMode.Unlimited, FlightPose = FlightPose.Hover }));
    }
}
