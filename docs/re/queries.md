# Voxel ray and the ray grid (kiln.queries)

What kiln.queries relies on, from the dev.28 research (server Steam build 26430253, client 26430625; the functions are
the same on both sides). Signatures: `sigdb/symbols/server.d/queries-voxel.json`.

## The ray
`queries/VoxelRay` (server RVA 0x6ac7e0, client 0xa0f770), Windows x64:

```c
void* VoxelRay(void* hit, void* voxelGrid, const float from[4], const float to[4], const uint8_t options[4]);
```

- Argument 1 is the output, argument 2 the `ecs::VoxelGrid` singleton of the world.
- `from`/`to` are world metres as floats, read with aligned loads: 16 readable bytes at a 16-byte boundary each.
- `options[0]` realm index (not checked by the function), `[1]` unknown (0), `[2]` stop at a cell whose data is not
  loaded (1), `[3]` skip thin terrain in the occupied-cell test (1, as the game's own ground and sight tests).
- A segment whose float length is at or below the constant at `queries/RayMinLength` (1e-20f) returns at once with
  "available, no hit": nothing was looked at.
- It walks half-metre cells, reads voxels only (no collider), and writes the realm's cell cache while it runs: tick
  thread only.

Hit record (32 aligned bytes are enough; 21 are written):

| Offset | | |
|---|---|---|
| +0x00 | float[3] | intersection point, valid with the hit flag |
| +0x0c | u32 | material id of the voxel |
| +0x10 | u16 | raw voxel |
| +0x12 | u8 | data was available |
| +0x13 | u8 | hit |
| +0x14 | u8 | the last cell visited was outside the realm's ray grid |

## Outside the grid reads as "loaded, empty"
The per-cell reader (`queries/VoxelCellRead`) answers 0 (data), 3 (chunk missing: queued, the ray stops and clears
"available") or 0x47 (outside the realm's ray grid). The ray treats 0x47 as an empty cell and goes on, so a segment
that leaves the grid can come back "available, no hit". +0x14 only remembers the last cell. kiln.queries therefore
tests both endpoints against the grid box before the call, with the reader's own arithmetic on the floats that are
passed: `d = p - origin` (float), `d >= 0`, `int(d) >> shift < count`.

## Layout (all captured by sigdb, none a literal in the service)
`ecs::VoxelGrid`: realm array pointer and u64 realm count (`queries/grid.realms`, `queries/grid.realm_count`); a realm
entry is `queries/realm.stride` bytes and starts with the pointer to its ray grid. Ray grid: float3 origin
(`queries/ray_grid.origin`), u32 chunk shift, horizontal and vertical chunk counts. These are the ray cache's grid
values, not the `VoxelWorld` tile geometry `Build.Grid` reports.

### The path query's fields
The path half (`sigdb/symbols/server.d/queries-path.json`) writes nine fields of the game's path query, all
captured: start, target, the iteration limit and the moves from the base defaults (`@queries/base_query.layout`), and
five from two readers of the query:
- `queries/QueryNormalizeBlocks`: the function that copies a query for one path grid and halves each search
  distance and free-space value unless that grid's cell size says otherwise, one block per field, horizontal and
  vertical in turn. Its second, fourth, fifth and sixth blocks give `queries/query.start_search_v`,
  `queries/query.target_search_v`, `queries/query.space_h` and `queries/query.space_v`. The pattern starts at the
  instruction before the first block, since the blocks differ only in their offsets. One strategy per build shape:
  server 27054986 (0x614a30) still reads the query's u32 fields at the same offsets but stores the per-grid copy as
  bytes (`movzx` + byte stores at +0xf0..+0xf7), and reads the later blocks through r10, so the 26430253 pattern no
  longer matches there. Until 0.2.0-dev.32.4 this was the probe `@queries/query_normalize.layout`; a probe needs every
  strategy to match, so the per-build strategies live on a site of their own.
- `@queries/query_target_type.layout`: the search driver's test of the target type against 1
  (PreferClosestTargetNode), which gives `queries/query.target_type`.

Both match once on the server and once on the client (0xf4, 0xfc, 0x100, 0x104 and 0x36 on Steam builds 26430253 and
26430625, and on server 27054986). kiln.queries requires the audited offsets before it writes. The normalizer's identical blocks can be
reordered without breaking the pattern; a changed capture therefore disables paths until the new layout is verified.

## Seen in the lab (dev28-01-world-queries, no player)
1000 of 1000 downward rays hit natural ground (material 0x2f2607aa); a 2-cell wall of terrain voxels 0xff01 and one of
building voxels 0xff81 both stop a ray 1 mm before their face, from either side; before `Build.Load` every ray is "not
loaded"; after a voxel write the ray sees the change a few steps later.

### The path result record (per build)
`queries/GetPathQueryResult` copies a finished query into the caller's record. kiln.queries reads the points pointer
(+0), the u64 point count and the PathfindingResult byte, all from sigdb captures of the function's own stores
(`queries/pathresult.count`, `queries/pathresult.counter`, `queries/pathresult.result`), one strategy per build shape:

| Build | Record stride | Counter | Result byte |
|---|---|---|---|
| server 26430253 (0x6533c0), client 26430625 (0x9b7530) | 0x1a0 | u32 +0x20 (`mov` / `89 47 20`) | +0x24 |
| server 27054986 (0x656fa0) | 0x178 | u16 +0x20 (`movzx` / `66 89 47 20`) | +0x22 |

The game's own callers on 27054986 clear `word [out+0x20]` and `byte [out+0x22]` before the call and test
`byte [out+0x22]` after it. Every strategy stores the result byte right after the counter, so the counter's width is
the distance between the two captures; kiln.queries does not read the counter, but checks that the whole record fits
its 0x28-byte buffer (`path_core.h` `path_result_layout`). A pair of captures that is no record a strategy stores
turns only `queries.path` (and `queries.reachability`) off, with the reason.


## Extended path schema qualification (emf-move, upcoming 0.2.47)

The new native Ex slots reuse `queries.path`'s build-gated PathQueryDefaults/Create/Get/Destroy functions and
`path_layout_supported`'s exact 0x110-byte schema. The additional query blocks are the matching EMF 0.6.22 MIT
`path_service.cpp`/`path_glue.cpp` schema: required/forbidden node masks at +0x5c/+0x60 (target masks +0x64/+0x68),
20 f32 costs +0x6c, three **f32** height differences +0xbc, flag +0xca, horizontal start search +0xf0 and profile room
+0x108/+0x10c. Move mask/jump bytes use the already captured moves offset. Existing GetPathQueryResult patterns
include the auxiliary array pointer/count stores +0x10/+0x18; this schema interprets them as per-point door IDs,
retaining only OpenDoor steps. The two captured counter/result layouts are unchanged (+0x20 u32/+0x24 and
+0x20 u16/+0x22). Unknown captured layouts refuse before engine calls.

Profile and NPC component leaves come from `kiln.types` by name with exact size/bounds checks and guarded copies;
no generated component record is compiled into these new services. The source-level schema is host-tested with
fake engine leaves and shifted reflection; these additions have **not** yet been qualified by merged-branch
realexe/fptool or a live game in this lane. No sigdb entries or build holds were changed here.
