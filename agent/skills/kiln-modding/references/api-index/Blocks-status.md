# Blocks (Kiln.Blocks): status

## StatusHold `upcoming` — What Kiln keeps for one holder of a status with a shield or a stun (`Blocks.StatusOn`).
- `StatusHold(int? ShieldLeft, bool Held)`
- `Held { get; init; } -> bool` — A stun's Kiln.CreatureControl hold is in place (the broker admitted it; the body stands once its current action has...
- `ShieldLeft { get; init; } -> int?` — What is left of its `StatusBlock.Absorbs` pool; null for a status with no shield.
