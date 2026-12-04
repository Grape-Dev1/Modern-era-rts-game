# Game assets

Everything in this folder is copied next to `rts_game` on every build (into `bin/assets/`).

## Models

- Format: glTF 2.0 binary (`.glb`), exported from Blender with **+Y Up**, no Draco compression.
- Real size in metres, the front of the unit facing +Z (Blender's -Y, the side you see in Front view),
  origin on the ground at the centre of the footprint.
- Materials: Principled BSDF with image textures for Base Color, Roughness/Metallic and Normal.
- Any material whose name contains `team` (use `team_paint`) is tinted with the owning player's colour.
- Moving parts are separate named objects: `hull`, `turret`, `barrel`. Empties named `muzzle` and
  `exhaust` mark where effects appear.
- Budgets: infantry 1.5k-3k triangles, vehicles 5k-15k, textures 512-2048 px.

The full checklist is in the art style guide (the "Blender export checklist" section).

## Placeholders

`models/varkov/*.glb` are generated stand-ins (bevelled armour, ERA, stowage, procedurally painted
512 px camo / track / fabric textures and baked mud and shading in vertex colours). Rebuild them with:

```
pip install numpy
python3 tools/models/make_placeholder_models.py
```

Vertex colours (glTF `COLOR_0`) are supported: RGB multiplies the base colour (use it for mud and
grime), alpha is ambient occlusion. In Blender, a colour attribute named `Col` exports as `COLOR_0`.

## Third-party assets

List every asset that someone else made in `CREDITS.md` the day it is added, with its author, link
and license. CC BY assets must also appear in the game's credits screen.
