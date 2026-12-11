// SPDX-License-Identifier: MIT
// A mod as More Spells is written: everything subscribed in OnLoad. A game client runs this OnLoad in its main menu, on the
// UI thread, before any world; a dedicated server runs it on the server world's thread. Since 0.2.0-dev.32.37 both work:
// the subscriptions are accepted at once and their native links go in at the server world's first step.
using Kiln;

namespace SampleClientLoad;

public sealed class ClientLoadMod : Mod
{
    public override void OnLoad()
    {
        Try("SpellEvents.OnCastStart", () => SpellEvents.OnCastStart((ref SpellCastStartEvent e) => { }));
        Try("SpellEvents.OnCastReady", () => SpellEvents.OnCastReady((ref SpellCastReadyEvent e) => { }));
        Try("SpellEvents.OnCast", () => SpellEvents.OnCast((ref SpellCastEvent e) => { }));
        Try("SpellEvents.OnImpact", () => SpellEvents.OnImpact((ref SpellImpactEvent e) => { }));
        Try("Abilities.OnDamage", () => Abilities.OnDamage((ref DamageCall c) => { }));
        Try("Combat.OnRelease", () => Combat.OnRelease((ref ReleaseEvent e) => { }));
        Try("Combat.OnCost", () => Combat.OnCost((ref CostEvent e) => { }));
        Try("Combat.OnRegen", () => Combat.OnRegen((ref RegenEvent e) => { }));
        Try("Combat.OnDamageCalculated", () => Combat.OnDamageCalculated((ref DamageCalculation e) => { }));
        // what a mod's generated [ImpactNative] module initializer hands over: Kiln registers it for this mod
        ImpactNativeAccess.Provide(RegisterNatives);
        Log.Info("sample-client-load: OnLoad done");
    }

    private static void RegisterNatives()
    {
        Abilities.Natives.Register("Ping", 0, _ => 1);
        Abilities.Natives.RegisterSync("Zap", 1, (ref NativeCall c) => 1);
    }

    private void Try(string api, Func<IDisposable> subscribe)
    {
        try
        {
            subscribe();
            Log.Info($"sample-client-load: {api} subscribed");
        }
        catch (Exception e)
        {
            Log.Error($"sample-client-load: {api} threw {e.GetType().Name}: {e.Message}");
        }
    }
}
