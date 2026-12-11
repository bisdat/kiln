// Made by tools/docs-site/snippets.py from docs/kiln/services/player-state.md: do not edit; edit the page or
// tools/docs-site/snippets.json and run python3 -I tools/docs-site/snippets.py
#pragma warning disable CS1591

namespace DocSnippets.docs_services_player_state_3
{
#line 79 "docs/kiln/services/player-state.md"
public sealed class SteepGroundJump : Mod
{
    private IDisposable? _jump;

    public override void OnLoad()
    {
        if (!Capabilities.Is("players.jump_selection")) return;
        _jump = Players.OnJumpSelecting((ref JumpSelection jump) =>
        {
            if (jump.Chosen == JumpType.Mountain)
                jump.Chosen = JumpType.Default;
        });
    }

    public override void OnUnload() => _jump?.Dispose();
}
#line default
}
