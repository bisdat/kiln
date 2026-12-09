// SPDX-License-Identifier: MIT
// Capability registry wiring for Kiln.Visuals: visuals.equipment, visuals.glider, and visuals.sync.
namespace Kiln;

internal static unsafe class VisualsCaps
{
    public const string Service = VisualsNative.Service;
    public const string Equipment = Visuals.EquipmentCapability;
    public const string Glider = Visuals.GliderCapability;
    public const string Sync = Visuals.SyncCapability;

    internal static readonly ServiceCapRows Rows = new(Service, Report, everySteps: 300);

    internal static bool EquipmentOn => VisualsRuntime.IsEquipmentAvailable();
    internal static bool GliderOn => VisualsRuntime.IsGliderAvailable();

    internal static void Require(string capability)
    {
        Rows.Ensure();
        if (capability == Equipment && EquipmentOn) return;
        if (capability == Glider && GliderOn) return;
        if (capability == Sync && VisualsRuntime.IsSyncAvailable()) return;
        throw ServiceCaps.Unavailable(capability);
    }

    internal static KilnUnavailableException Off(string capability, string fallbackDetail)
    {
        Rows.Ensure();
        Report();
        return ServiceCaps.Unavailable(capability, fallbackDetail);
    }

    private static void Report()
    {
        var here = VisualsNative.T != null;
        if (!here)
        {
            ServiceCaps.LowerFeatures(Service, Equipment, Glider);
        }
        else if (VisualsNative.TryStatus(out var st))
        {
            var detail = VisualsNative.DetailText(in st);
            if (st.EquipmentHookInstalled != 0)
            {
                ServiceCaps.TakeBackOff(Equipment);
            }
            else if (Capabilities.Is(Equipment))
            {
                ServiceCaps.LowerOff(Equipment, CapabilityReason.Faulted,
                    detail.Length > 0 ? detail : "kiln.visuals ResolveEquipmentVisuals hook is not active");
            }

            if (st.GliderHookInstalled != 0)
            {
                ServiceCaps.TakeBackOff(Glider);
            }
            else if (Capabilities.Is(Glider))
            {
                ServiceCaps.LowerOff(Glider, CapabilityReason.Faulted,
                    detail.Length > 0 ? detail : "kiln.visuals ResolveSpawnEntityMid hook is not active");
            }
        }

        ServiceCaps.Static(Sync, here && Network.Available, CapabilityReason.ServiceMissing,
            !here ? "kiln.visuals is not loaded" : "kiln.net is not available", Service, "kiln.net");
    }
}
