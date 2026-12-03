/*
 * prototype_hook.hpp
 * -----------------------------------------------------------------------------
 * Diagnostic hook for the world-matrix render broadcast
 * (0x107ED9B0: ECX = a holder whose first dword is the engine::render::Drawable
 *  pointer, stack arg = 64-byte composed world matrix).
 *
 * Resolved static chain (pinned build d331be20...):
 *
 *   controlled GameObject*
 *     --GameObject attribute named by core::Name @ 0x112834C8-->
 *       engine::Attribute<engine::render::Drawable>*
 *         [+0x04] -> engine::render::Drawable*
 *
 * The render broadcast passes that same Drawable* in *thisPtr. Matching it lets
 * us capture the composed world matrix (translation = m[12..14]) for the player
 * and prove identity, which was the outstanding blocker.
 *
 * The controlled GameObject is re-resolved every refresh from the stable
 * PoiManager global + handle/generation table, so recreated players are handled.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cstdint>

#include "protocol.hpp"

namespace bridge {
namespace hook {

// Installs the inline detour (idempotent).
void installWorldMatrixHook();

// DEV MENU recon: if prototype_devmenu.txt is truthy, rewrite the engine build-type string
// "RAD_FINAL" -> "RAD_RELEASE" in memory (process-local, reversible; no game-file change) to
// enable the built-in DEV MENU. No-op otherwise.
void applyBuildTypePatch();

// Raw 5+-byte jmp detour at an arbitrary code address (used by the D3D9 hook,
// whose target is a COM method function shared by all devices). Returns the
// call-through trampoline, or nullptr on failure. Not for casual use.
void* installRawInlineHook(std::uintptr_t target, std::size_t patchLen, void* hookFn);

// Re-resolves the controlled GameObject and its Drawable from live memory.
// Call this periodically from the bridge thread (read-only). Safe to call when
// the hook is not installed (no-op).
void refreshPlayers();

// Copies the latest captured player world position. Returns false until a render
// broadcast for the player's Drawable has been observed.
bool playerPosition(Vec3& out);

// Copies the player's heading in degrees (from the followed GameObject's world
// matrix). Returns false until the follow target is resolved.
bool playerHeading(float& out);

// Copies the player's velocity (game units/second), derived from successive
// timestamped position samples. Returns false until enough samples exist.
bool playerVelocity(Vec3& out);

// The Drawable* currently associated with the controlled GameObject (0 if none).
std::uint32_t playerDrawable();

// --- Guest render camera (recovered via the 0x106DCE40 hook) --------------
// The live pure3d::Camera render-view object pointer (0 until captured).
std::uint32_t renderViewObject();
// Copies the camera's 4x4 world transform (render-view object +0x90), row-major.
// Returns false if no camera has been captured yet.
bool cameraWorldMatrix(float out[16]);
// Copies the camera projection parameters: horizontal/vertical FOV (radians),
// near/far clip, aspect. Returns false if unavailable.
bool cameraProjectionParams(float& hfov, float& vfov, float& near_clip, float& far_clip,
                            float& aspect);

// Copies the engine's ACTUAL view matrix (render-view object +0x50; world -> camera). This
// is the matrix the renderer uses, and is NOT exactly inv(+0x90). Returns false if absent.
bool engineViewMatrix(float out[16]);

// Ground-truth player identity from the active ChaseCamera's +0x20 follow handle.
// playerGameObject() = the resolved followed GameObject*; playerHandle() = the raw
// handle {index(low16), generation(high16)}. Both are 0 until the camera resolves.
// Used by the D3D9 mesh path to recognise the player's batch element (a DATA
// relationship, not a heuristic).
std::uint32_t playerGameObject();
std::uint32_t playerHandle();

// Set/clear a synthetic XInput gamepad state. While active, the engine's own
// XInputGetState calls are overridden with these values (left stick + A button),
// so the game's normal input path drives Mercer. Focus-independent; no OS input.
void setGamepadInput(float move_x, float move_y, bool jump);
void clearGamepadInput();

// Override the guest render camera's world transform (render-view object +0x90) with
// `xform` (row-major, row-vector), so the guest renders from GTA's viewpoint. Call with
// valid=false to stop overriding. Only applies while the XInput injection is active.
void setCameraOverride(const float xform[16], bool valid);

// SCOPED override: instead of writing the render-view camera (+0x90, which the engine
// also uses for streaming/culling and eventually crashes on), leave the engine camera
// alone and make the D3D9 layer correct the PLAYER's own world matrices (see
// prototype_d3d9.cpp). Same visual effect for the character, no engine-camera race.
void setCameraScoped(bool scoped);
bool cameraScopedActive();
// When true, the GTA camera transform is fed INTO the engine's own render-view push (its
// full update runs from it) instead of poking +0x90 afterwards.
void setCameraXformSub(bool on);
bool cameraXformSubActive();

// Match the guest render projection to GTA's: `vfov_rad` vertical FOV (radians) and
// `aspect` (w/h). When the override is armed, these are written to the render-view
// camera's FOV/aspect/tan fields so the guest mask is a 1:1 render of GTA's view.
void setCameraProjection(float vfov_rad, float aspect);

// Copies the armed GTA projection aspect (w/h) last sent via setCameraProjection.
// 0 until set. Used by the scoped correction to reconcile the engine's own aspect.
float cameraAspect();

// True while a camera override is armed; the published frame carries this so the
// compositor can use an identity warp (the guest already rendered from GTA's camera).
bool cameraOverrideActive();

// Copies the armed override camera world transform (row-major; = GTA camera mapped into
// Prototype world). Returns false when not armed. Used by the scoped correction.
bool cameraOverrideTransform(float out[16]);

// Prototype's OWN camera (row-major world transform) captured before substitution, and its
// vertical FOV in radians. Option B: GTA's camera is driven from this so Prototype owns look.
bool protoCameraXform(float out[16]);
float protoCameraFov();

// Enables/disables the legacy mover detector (used only when no player Drawable
// is known yet). Defaults off so logs stay readable.
void setMoverLogging(bool on);

}  // namespace hook
}  // namespace bridge
