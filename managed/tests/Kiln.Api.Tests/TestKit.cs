// SPDX-License-Identifier: MIT
// The fake-table registration lives in Kiln.TestKit, shared with the kit's own tests.
global using FakeServiceRegistration = Kiln.TestKit.FakeServiceRegistration;
using Xunit;

[assembly: CollectionBehavior(DisableTestParallelization = true)]

namespace Kiln.Api.Tests;

/// <summary>Kiln.TestKit's module initializer puts the kit's backend in place over Kiln.Api's placeholder, at the first
/// touch of a kit type. Left to that touch it ran inside whichever test came first, after that test had read
/// <c>Backend.Current</c>, so a test that restores "the backend it found" (ReflectedSafetyTests) failed when it ran
/// first: NullBackend expected, KitBackend found. Run it once as this assembly loads, before any test reads the
/// backend: every test then starts from the same one, whatever the order.</summary>
internal static class KitBackendFirst
{
#pragma warning disable CA2255  // a test assembly: the kit's backend must be in place before the first test
    [System.Runtime.CompilerServices.ModuleInitializer]
#pragma warning restore CA2255
    internal static void Init() =>
        System.Runtime.CompilerServices.RuntimeHelpers.RunModuleConstructor(typeof(Kiln.TestKit.RecordingBackend).Module.ModuleHandle);
}

/// <summary>A backend that records log lines and lets a test say whether it is on the tick thread (Kiln.TestKit's
/// <see cref="Kiln.TestKit.RecordingBackend"/>: lines, tables, the tick-thread switch).</summary>
internal sealed class FakeBackend : Kiln.TestKit.RecordingBackend;

/// <summary>Fresh Kiln state per test: a temp kiln folder, empty bus, configs, commands and permissions.</summary>
public abstract class KilnTest : IDisposable
{
    private static ulong _owners = 100;
    private readonly IKilnBackend _previousBackend = Kiln.Backend.Current;
    internal readonly FakeBackend Backend;
    protected readonly string Root;
    private readonly List<ModContext> _mods = [];
    private ulong _step = 1;

    protected KilnTest()
    {
        Backend = new FakeBackend();
        Kiln.Backend.Current = Backend;
        var dir = Path.Combine(Path.GetTempPath(), "kiln-api-tests-" + Guid.NewGuid().ToString("N"));
        Root = Path.Combine(dir, "kiln");
        Directory.CreateDirectory(Path.Combine(Root, "config"));
        Directory.CreateDirectory(Path.Combine(Root, "control"));
        KilnPaths.Root = Root;
        KilnPaths.Config = null!;  // back to <root>/config (a test may have pointed it at a profile's configDir)
        ServiceTick.Reset();
        ServiceTick.AutoStartEnabled = false;
        OffTickPoller.InlineForTests = true;  // file polls run in Step() as before; a poll test turns it off for itself
        Events.Reset();
        Config.Reset();
        Commands.ResetForTests();
        ConsoleControl.ResetForTests();
        PermissionStore.Reset();
        Permissions.ResetForTests();
        Permissions.FindPlayer = _ => null;
        Permissions.FindPlayerBySteamId = _ => null;
        Arg.OnlinePlayers = () => [];
        Arg.PositionOf = _ => null;
        Arg.FindItem = _ => null;
        Arg.SearchItems = (_, _) => [];
        HostAccess.Current = null;
    }

    public virtual void Dispose()
    {
        try
        {
            // Derived fixtures must keep their native fakes alive until every owner's cleanup has run.
            foreach (var m in _mods) m.Retire();
            HostAccess.Current = null;
            Config.Reset();
            try
            {
                Directory.Delete(Path.GetDirectoryName(Root)!, recursive: true);
            }
            catch (IOException)
            {
            }
        }
        finally
        {
            if (ReferenceEquals(Kiln.Backend.Current, Backend)) Kiln.Backend.Current = _previousBackend;
        }
    }

    internal ModContext NewMod(string id)
    {
        var ctx = HostAccess.CreateContext(new ModInfo(id, id, "1.0.0", Path.Combine(Root, "mods", id)), ++_owners,
            Path.Combine(Root, "data", id));
        _mods.Add(ctx);
        return ctx;
    }

    /// <summary>Runs <paramref name="body"/> as code of <paramref name="mod"/>.</summary>
    internal static T As<T>(ModContext? mod, Func<T> body)
    {
        var previous = HostAccess.Current;
        HostAccess.Current = mod;
        try
        {
            return body();
        }
        finally
        {
            HostAccess.Current = previous;
        }
    }

    internal static void As(ModContext? mod, Action body) => As<int>(mod, () =>
    {
        body();
        return 0;
    });

    /// <summary>One service tick (as the host would drive it).</summary>
    internal void Step(int n = 1)
    {
        for (var i = 0; i < n; i++) ServiceTick.Run(HostAccess.Tick(++_step, (uint)_step * 2, 2, 0, 40.8));
    }

    internal ulong CurrentStep => _step;
}
