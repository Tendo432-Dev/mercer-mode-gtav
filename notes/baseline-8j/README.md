# Baseline: SESSION 8j

New confirmed baseline (2026-10-05). Inside-out guest render FIXED.

- Mercer composites into GTA fully shaded and correctly oriented.
- Prototype world + buildings render solid (no see-through geometry).

## Fix
`prototype_d3d9.cpp`: `IDirect3DDevice9::SetRenderState` vtable hook (`kVtSetRenderState = 57`,
`HookedSetRenderState`) inverts `D3DRS_CULLMODE` (CCW <-> CW) while
`cameraOverrideActive() || cameraXformSubActive()`. Corrects front faces for the whole guest scene
without mirroring (no rotation drift).

## Runtime toggles
Prototype dir:
- `prototype_camoverride.txt = 1`
- `prototype_xformsub.txt = 1`
- `prototype_diag.txt = mercer_matte`
- `prototype_feetoffset.txt = 0.15`
- no `prototype_mirror.txt`, no `prototype_fovoverride.txt`
- `prototype_disable_select.txt = 1` (swallows the Back/Select button that opens Prototype's
  web-targets menu; set to `0` to re-enable)

GTA dir:
- `proto_compositor.txt = guest_reproject`
- `gta_hide_player.txt = 1`

## Open issues
1. Mercer vanishes when Prototype's upgrade menu (Select) opens.
2. ~30-min engine crash (`engine+0x663ED0`) soak.
3. True unfocused-input fix (deferred).
4. Radar/minimap overlap of the composite (deferred).

See `MODLOG.md` SESSION 8j and `notes/CHECKPOINT.md`.
