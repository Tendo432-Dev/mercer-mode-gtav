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
// call-through trampoline, or nullptr on failure. Not for casual use. origOut (optional) gets the
// trampoline before the jump is written, so a call during installation never sees a null original.
void* installRawInlineHook(std::uintptr_t target, std::size_t patchLen, void* hookFn,
                           void** origOut = nullptr);

// Re-resolves the controlled GameObject and its Drawable from live memory.
// Call this periodically from the bridge thread (read-only). Safe to call when
// the hook is not installed (no-op).
void refreshPlayers();

// Copies the latest captured player world position. Returns false until a render
// broadcast for the player's Drawable has been observed.
bool playerPosition(Vec3& out);
// The followed GameObject's own matrix translation (his object, not the camera's follow point, which drifts off him
// in some moves). False until it has been read.
bool playerObjectPosition(Vec3& out);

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

// True while GTA's camera follows Prototype's own camera (ClientFrame
// host_follows_guest_camera). The engine camera is left alone; published frames are
// marked "cameras coincide" so the compositor overlays them directly.
void setHostFollowsCamera(bool on);
bool hostFollowsCamera();

// Takeover walls: GTA held Mercer at a Los Santos wall. Moves him to (x, z) in Prototype world
// (his own height and facing are kept) via go_Teleport on the engine thread; each `seq` once.
void requestWallCorrection(float x, float z, std::uint64_t seq);

// What Los Santos has done to the controlled ped so far (ClientFrame.damage_taken, GTA health
// points, only grows). The difference comes out of Mercer's health on the engine thread.
void submitHostDamage(float total);
// The surface of the host's water under Mercer (ClientFrame.water_y, Prototype y in metres), or
// have = false for none. While his feet are under it, Prototype's own water manager has him in water.
void submitHostWater(bool have, float surfaceY);
// GTA's clock (ClientFrame.clock_hours, hours 0..24), or have = false for none. With
// prototype_timeofday.txt = host, Prototype's own time of day is set to it on the engine thread.
void submitHostClock(bool have, float hours);
// The people mirror. submitHostPeople: who the host says is near Mercer (ClientFrame.people rows
// of seven ints: id, position in cm, facing * 1000, flags), or on = false for "no mirror". The
// stand-ins are made, moved and removed on the engine thread. collectPeople: one row of eleven
// ints per stand-in for ServerFrame.people (see shared/protocol.hpp), at most `room`.
void submitHostPeople(bool on, const std::int32_t* rows, std::size_t count);
std::size_t collectPeople(std::int32_t (*out)[11], std::size_t room);
// His disguise for ServerFrame.disguise: 0, a person's id, or -1.
std::int32_t disguiseNow();
// Mercer's health as a share of his full bar (0..1), -1 = not read yet (ServerFrame.health).
float healthNow();
// ClientFrame.heal_seq / menu_seq: a new value heals him to the full bar / presses Start once (menu_open: the
// state the host wants; no Start when Prototype is known to be there already).
void submitHostHeal(std::uint64_t seq);
void submitHostMenu(std::uint64_t seq, bool wantOpen);
// ServerFrame.proto_paused: Prototype's own pause flag (gameflow_IsPaused): 1 paused, 0 running, -1 not read.
int enginePaused();
// ClientFrame.gta_paused / menu_open, every frame: GTA's pause menu pauses Prototype's simulation (gameflow_Pause, no
// menu) until it closes; the real pad's Start reaches Prototype only while the F5 menu is open.
void submitHostPause(bool gtaPaused, bool menuOpen);
// His skeleton for the host while he wears a disguise (ServerFrame.skeleton); empty otherwise. Any thread.
void skeletonNow(std::vector<std::int32_t>& out);
// His joints as they are at this moment (the draw side, when it takes the camera): his pose and his
// object's matrix read now. Empty when he wears no disguise or has no pose.
void skeletonAtDraw(std::vector<std::int32_t>& out);
// The people in his hand that are whole bodies: {id, then 9 numbers a joint as skeletonNow} each.
void posedNow(std::vector<std::vector<std::int32_t>>& out);
// How the loose objects held or flung are turned (ServerFrame.turned).
void turnedNow(std::vector<people::TurnRow>& out);
// ServerFrame.cut: the pieces of the people Prototype has cut in two ({id, piece, joints...} each).
void cutNow(std::vector<std::vector<std::int32_t>>& out);
// ClientFrame.cut_by_host: the host draws the halves itself, so Prototype's pieces stay out of his picture.
void setCutByHost(bool byHost);
// ClientFrame.guns in; ServerFrame.gun out (the gun in his hands).
void submitHostGuns(const std::vector<std::vector<std::int32_t>>& guns);
void gunNow(std::vector<std::int32_t>& out, std::vector<std::vector<std::int32_t>>& lying);
// Where Prototype's own cars stand in for the host's: {x, y, z, reach} each, in Prototype's world.
// Nothing of Prototype's is to be drawn there (the host draws its car). Any thread.
unsigned hiddenPlaces(float out[][4], unsigned max);

// World feed: revision `rev` of Los Santos around Mercer, as `count` boxes of ten ints each
// (ClientFrame.world_boxes: centre, half-extents, kind, own axis, id; Prototype world, cm).
// They become colliders on the engine thread; rev 0 with no boxes removes them. A revision already
// received is ignored. worldFeedRev() is the newest revision received.
void submitWorldFeed(std::uint32_t rev, const std::int32_t* boxes, std::size_t count);
std::uint32_t worldFeedRev();
// True while Mercer's world is the void with our own ground plane under him; y = its height.
bool guestVoidFloor(float& y);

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
