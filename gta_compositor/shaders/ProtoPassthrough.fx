// Prototype <-> GTA V compositor.
//
// The ProtoCompositor add-on uploads Prototype's Mercer-only matte into PROTOCOLOR
// (RGBA8, coverage in alpha), its depth into PROTODEPTH (float32), and reads the
// GTA bridge's placement block ("Local\ProtoGtaPlacement"): the GTA gameplay
// camera basis, and the rigid transform T_align (Prototype world -> GTA world)
// solved from the player correspondence.
//
// Two placement paths:
//   * impostor (ProtoDebug 0..3): screen-space box/scale approximation (scaffolding).
//   * guest_reproject (ProtoDebug 4/5): for each GTA pixel, march the GTA camera ray,
//     map it into the guest camera via W = inv(V_host)*inv(T_align)*V_guest, and find
//     where it crosses the guest surface using the guest depth. No host depth yet
//     (occlusion against GTA's depth is the next stage).
//
// Diagnostic modes (proto_compositor.txt): off / color / matte / bbox / depth /
// guest_reproject / guest_reproject_debug.
//
// Lighting passthrough (proto_lighting.txt, LightMode; guest_reproject composite only):
// Mercer's colour comes lit by Prototype's own fixed light. Before he is composited it
// is graded towards the light GTA's scene has where he stands:
//   * screen estimate (PS_LightDown + PS_LightEstimate): GTA's own picture around and
//     under him - a ring of samples about his screen position, weighted to GTA surfaces
//     at about his distance (GTA's depth), log-averaged (a street lamp does not swamp
//     it) and eased over ~0.35 s - gives the local light level and colour;
//   * clock prior (gta_bridge scene_light.cpp -> Local\ProtoGtaLighting): GTA's time of
//     day, weather and "inside an interior" give a level and colour of their own;
//   * the two are fused in log space; Prototype's own shading contrast is softened as
//     the light drops (night is mostly ambient light), and the result multiplies his
//     linear colour. The HUD (guest depth 0) is never graded; effects only partly.
// No normals cross the bridge, so GTA's sun direction is not applied (see MODLOG).
// Engine side (prototype_timeofday.txt = host on the guest): Prototype's own time of day
// follows GTA's clock and the frames carry flag 16 (GuestOwnClock); the clock prior is
// then already in his colour and only the local difference from it is graded here.
#include "ReShade.fxh"

texture ProtoColorTex : PROTOCOLOR;
texture ProtoDepthTex : PROTODEPTH;
sampler sProtoColor { Texture = ProtoColorTex; AddressU = CLAMP; AddressV = CLAMP; };
sampler sProtoDepth { Texture = ProtoDepthTex; MinFilter = POINT; MagFilter = POINT; AddressU = CLAMP; AddressV = CLAMP; };

uniform bool ProtoActive = false;
uniform int ProtoDebug = 0;
uniform float ProtoFrameId = 0.0;
uniform float2 ProtoSize = float2(1920, 1200);
uniform float4 ProtoRect = float4(0.0, 0.0, 1.0, 1.0);
uniform float ProtoAge = 0.0;
uniform float2 ProtoNearFar = float2(0.1, 1000.0);

// Impostor placement (from the GTA bridge placement block).
uniform bool ProtoValid = false;
uniform float2 ProtoScreenUV = float2(0.5, 0.5);       // projected Mercer world point (screen UV)
uniform float2 ProtoMatteCenter = float2(0.5, 0.5);    // matte coverage box centre (matte UV)
uniform float2 ProtoMatteHalf = float2(0.25, 0.25);    // matte coverage box half-size (matte UV)
uniform float ProtoScale = 1.0;                        // matte UV -> screen UV scale
uniform float ProtoDepth = 0.0;                        // GTA view distance (m)
uniform float ProtoFov = 0.0;
uniform float ProtoAspect = 1.7778;
uniform float ProtoLatency = 0.0;                      // ms
// GTA's own world->screen projection of the SAME world point (validation).
uniform bool ProtoNativeValid = false;
uniform float2 ProtoNativeUV = float2(0.5, 0.5);

// --- Guest-depth reprojection (T_align + guest camera + GTA camera) ---------
// ProtoReproject is true only while the add-on has a valid guest view/proj, a
// valid T_align, and a fresh frame. pm = (dot(p,WarpC0),dot(p,WarpC1),dot(p,WarpC2)) + WarpT
// maps a GTA camera-space point p to the guest camera.
uniform bool ProtoReproject = false;
uniform float3 WarpC0 = float3(1.0, 0.0, 0.0);
uniform float3 WarpC1 = float3(0.0, 1.0, 0.0);
uniform float3 WarpC2 = float3(0.0, 0.0, 1.0);
uniform float3 WarpT = float3(0.0, 0.0, 0.0);
uniform float2 HostTan = float2(0.7, 0.7);   // (tan(hfov/2), tan(vfov/2)) of GTA
uniform float2 GuestTan = float2(0.7, 0.7);  // (tan(hfov/2), tan(vfov/2)) of the guest
uniform float2 GuestPlanes = float2(0.3, 7500.0);  // guest near/far

// --- Host-depth occlusion (GTA depth test) ----------------------------------
// ReShade exposes GTA's depth buffer as ReShade::DepthBuffer. Linearse it with
// GTA's gameplay near/far (from the placement block) and reject guest pixels that
// are behind GTA's own surface at that pixel (a wall/building in front of Mercer).
uniform bool HostOcclude = true;
uniform float2 HostPlanes = float2(0.15, 10000.0);  // GTA near/far (m)
uniform bool HostReversedZ = true;                  // GTA depth is reversed-Z
uniform float HostDepthScale = 1.0;                 // calibration (1.0)
uniform float HostDepthBias < ui_type = "drag"; ui_min = 0.0; ui_max = 2.0; ui_step = 0.005; ui_label = "Host depth bias (m)";
    ui_tooltip = "How far behind GTA's surface the guest may still show (feet on the ground)."; > = 0.10;
uniform float HostSlopeBias < ui_type = "drag"; ui_min = 0.0; ui_max = 40.0; ui_step = 0.1; ui_label = "Host depth bias per grazing slope";
    ui_tooltip = "Extra bias where GTA's surface is seen at a grazing angle (its depth changes fast down the screen): keeps Mercer's lower body from being clipped by the ground."; > = 0.5;
uniform float HostMaxBias < ui_type = "drag"; ui_min = 0.1; ui_max = 10.0; ui_step = 0.1; ui_label = "Largest host depth bias (m)"; > = 0.6;
uniform float HostCoincidentTol < ui_type = "drag"; ui_min = 0.0; ui_max = 3.0; ui_step = 0.05; ui_label = "Coincident host depth tol (m)";
    ui_tooltip = "A host surface at ~the guest's own depth is the coincident host character (the hidden ped), not an occluder. Set 0 for a strict depth test."; > = 0.8;

uniform float Timer < source = "timer"; >;
uniform float FrameTime < source = "frametime"; >;  // ms

// --- Lighting passthrough (set by the add-on; no UI, so the preset never pins them) ---
// LightMode: 0 off, 1 auto (screen + clock), 2 screen only, 3 clock only,
// 4 split (auto on the right half of the screen, Prototype's own light on the left),
// 5 debug (auto + the samples and three swatches: screen, clock, result).
uniform int LightMode = 0;
uniform float LightStrength = 1.0;             // 0 = Prototype's light .. 1 = full grade
uniform float LightReference = 0.12;           // GTA's linear log-average luminance around him that counts as full daylight
uniform float2 GuestBodyLuma = float2(0.0, 0.0);  // his own mean linear luminance in the guest frame, share of the frame
uniform bool LightHostValid = false;           // the clock prior below is fresh
uniform float LightClock = 12.0;               // GTA's clock, hours 0..24
uniform float4 LightWeather = float4(0.0, 0.0, 0.0, 0.0);  // cloud, fog, snow, rain (0..1)
uniform float LightInterior = 0.0;             // 1 = the player ped is in an interior
uniform bool GuestOwnClock = false;            // frame flag 16: Prototype's own time of day follows GTA's clock
// Mercer's shadow: GTA's sun in GTA camera space (xyz, towards the sun) and how hard a shadow it casts (w).
uniform float4 SunView = float4(0.0, 0.0, 0.0, 0.0);

// Tuning (edit + Reload in ReShade; the bridge's own estimates, not GTA data).
static const float kLightDepthFalloff = 6.0;  // m: GTA surfaces this much nearer/farther than him count 1/e
static const float kLightEaseMs = 350.0;      // time constant of the screen estimate
static const float kScreenGainMin = 0.05;     // darkest the screen estimate may make him
static const float kScreenGainMax = 1.20;     // brightest (GTA brighter than the reference)
static const float kDayFloor = 0.40;          // outdoors in full day he is never darker than this
static const float kScreenWeight = 0.65;      // auto: share of the screen estimate against the clock
static const float kScreenTint = 0.45;        // share of the surroundings' colour taken as the light's colour
static const float kNightGain = 0.28;         // clock prior: linear gain at night, outdoors
static const float kInteriorGain = 0.70;      // clock prior: inside, lamps light him whatever the hour
static const float kNightContrast = 0.65;     // his own shading's contrast at no light (1 = untouched)
static const float kNightSaturation = 0.80;   // his colour's saturation at no light
static const float kExtrasRelight = 0.40;     // how much effects (smoke, glows) follow the grade
static const float3 kSunTint = float3(1.00, 0.97, 0.92);
static const float3 kGoldenTint = float3(1.00, 0.80, 0.60);
static const float3 kOvercastTint = float3(0.93, 0.96, 1.00);
static const float3 kMoonTint = float3(0.72, 0.80, 1.00);
static const float3 kInteriorTint = float3(1.00, 0.95, 0.86);
static const float3 kWhite = float3(1.0, 1.0, 1.0);

// GTA's frame at 1/8 size, linear colour weighted by how near his distance each texel
// is (rgb * w, w); its mips average whole areas for the estimate.
texture LightDownTex { Width = BUFFER_WIDTH / 8; Height = BUFFER_HEIGHT / 8; Format = RGBA16F; MipLevels = 3; };
sampler sLightDown { Texture = LightDownTex; AddressU = CLAMP; AddressV = CLAMP; };
// The eased screen estimate: rgb = light colour * level (linear), a = confidence 0..1.
texture LightNowTex { Width = 1; Height = 1; Format = RGBA16F; };
sampler sLightNow { Texture = LightNowTex; MinFilter = POINT; MagFilter = POINT; MipFilter = POINT; };
texture LightPrevTex { Width = 1; Height = 1; Format = RGBA16F; };
sampler sLightPrev { Texture = LightPrevTex; MinFilter = POINT; MagFilter = POINT; MipFilter = POINT; };

// GTA window depth [0,1] -> linear view-space distance (m).
float HostLinear(float d)
{
    const float n = HostPlanes.x, f = HostPlanes.y;
    float z;
    // At the near plane (within 0.15 mm of it) is not GTA's world: GTA's minimap writes its block at
    // the near plane, and nothing real can be that close to the camera. Treated as nothing (the sky),
    // so it hides nothing of Prototype's (11-29: the gap by the minimap).
    if (HostReversedZ)
        z = (d > 0.0 && d < 0.999) ? n * f / (n + d * (f - n)) : 1e9;
    else
        z = d < 1.0 ? n * f / (f - d * (f - n)) : 1e9;
    return z * HostDepthScale;
}

// GTA's depth for the pixel at `uv` as a linear distance.
float HostDepth(float2 uv)
{
    return HostLinear(tex2Dlod(ReShade::DepthBuffer, float4(uv, 0, 0)).r);
}

// 1-metre bands (warm near, dark far), for the depth debug views.
float3 bands(float z)
{
    const float t = frac(z);
    return lerp(float3(0.08, 0.08, 0.08), float3(1.0, 0.85, 0.3), step(0.5, t)) *
           saturate(1.5 - z / 100.0);
}

// Window depth [0,1] (0 = near) -> guest forward distance in metres.
float GuestLinear(float d)
{
    const float n = GuestPlanes.x, f = GuestPlanes.y;
    return n * f / max(f - d * (f - n), 1e-3);
}

// March a GTA-camera-space ray (z = +forward) from zNear to zFar, mapping each point
// into the guest camera. On the first step at/behind the guest surface, return its
// guest UV and guest forward distance.
bool GuestHit(float3 ray, float zNear, float zFar, out float2 muv, out float zm)
{
    const int kSteps = 40;
    [loop] for (int i = 0; i <= kSteps; ++i)
    {
        const float t = float(i) / float(kSteps);
        const float z = (i == 0) ? zNear : zNear * pow(zFar / max(zNear, 1e-3), t);
        const float3 p = ray * z;
        const float3 pm = float3(dot(p, WarpC0), dot(p, WarpC1), dot(p, WarpC2)) + WarpT;
        if (pm.z <= 1e-4) continue;  // behind the guest camera
        const float2 ndc = float2(pm.x / (pm.z * GuestTan.x), pm.y / (pm.z * GuestTan.y));
        if (any(abs(ndc) > 1.0)) continue;  // outside the guest frustum
        float2 suv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);  // matte rows top-down
        const float zsurf = GuestLinear(tex2Dlod(sProtoDepth, float4(suv, 0, 0)).r);
        if (pm.z >= zsurf)
        {
            // Refine: settle on the guest surface's own GTA-space distance.
            float zg = z;
            [loop] for (int k = 0; k < 3; ++k)
            {
                const float3 pk = ray * zg;
                const float3 mk = float3(dot(pk, WarpC0), dot(pk, WarpC1), dot(pk, WarpC2)) + WarpT;
                if (mk.z <= 1e-4) break;
                const float2 nk = float2(mk.x / (mk.z * GuestTan.x), mk.y / (mk.z * GuestTan.y));
                if (any(abs(nk) > 1.0)) break;
                // Same row order as the march above (matte rows top-down); the background is window depth 1
                // (GuestLinear tops out at the far plane there, so it is tested on the raw depth).
                const float2 kuv = float2(nk.x * 0.5 + 0.5, 0.5 - nk.y * 0.5);
                const float dk = tex2Dlod(sProtoDepth, float4(kuv, 0, 0)).r;
                if (dk >= 1.0) break;
                suv = kuv;
                zg = GuestLinear(dk);
            }
            muv = suv;
            zm = zg;
            return true;
        }
    }
    return false;
}

// --- Mercer's shadow on GTA's world ---------------------------------------------
// The human (11-28): "I want to be able to see his shadow ... do it with the lighting passthrough".
// From a GTA surface point near him, step towards GTA's sun; where a step lands inside his body as the
// guest depth sees it (behind his front surface, by less than his thickness), the point is in his
// shadow. Only his body counts (alpha ~1): effects and the HUD cast none.
static const float kShadowReach = 9.0;    // m: GTA surfaces further than this from his hips are not tested
static const float kShadowLen = 6.0;      // m: the longest ray towards the sun (a low sun's long shadow)
static const float kShadowThick = 0.45;   // m: how deep behind his visible surface he still is
static const float kShadowDark = 0.60;    // how much of GTA's (linear) light his shadow takes - the sun's share; ambient stays
float MercerShadow(float3 P, float2 pixel)
{
    if (SunView.w <= 0.01 || ProtoDepth < 0.3)
        return 0.0;
    const float3 hips = float3((ProtoScreenUV.x * 2.0 - 1.0) * HostTan.x, (1.0 - ProtoScreenUV.y * 2.0) * HostTan.y, 1.0) * ProtoDepth;
    if (length(P - hips) > kShadowReach)
        return 0.0;
    const float3 L = normalize(SunView.xyz);
    // Only near his shadow's corridor (his body - hips +-1 m - swept away from the sun) can a point be
    // in it: everything else is left before the march (the human, 11-28: "getting a lot of frame dip").
    {
        const float3 a = hips, d = -L * kShadowLen;
        const float t = saturate(dot(P - a, d) / dot(d, d));
        if (length(P - (a + d * t)) > 1.7)
            return 0.0;
    }
    // Even steps of ~12 cm, each pixel's set shifted by a little noise (seen 11-28, SHADOW_diff.png: with
    // 32 steps spaced quadratically the shadow's far edge broke into spikes).
    const int kSteps = 48;
    const float jitter = frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
    [loop] for (int i = 0; i < kSteps; ++i)
    {
        const float3 q = P + L * (0.05 + kShadowLen * (float(i) + jitter) / float(kSteps));
        const float3 pm = float3(dot(q, WarpC0), dot(q, WarpC1), dot(q, WarpC2)) + WarpT;
        if (pm.z <= 1e-3)
            continue;
        const float2 ndc = float2(pm.x / (pm.z * GuestTan.x), pm.y / (pm.z * GuestTan.y));
        if (any(abs(ndc) > 1.0))
            continue;
        const float2 suv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
        if (tex2Dlod(sProtoColor, float4(suv, 0, 0)).a < 0.9)
            continue;
        const float behind = pm.z - GuestLinear(tex2Dlod(sProtoDepth, float4(suv, 0, 0)).r);
        if (behind > 0.02 && behind < kShadowThick)
            return SunView.w;
    }
    return 0.0;
}

// --- Lighting passthrough ------------------------------------------------------
float Luma(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }
float3 ToLinear(float3 c) { return pow(max(c, 0.0), 2.2); }
float3 ToDisplay(float3 c) { return pow(max(c, 0.0), 1.0 / 2.2); }
float3 UnitLuma(float3 c) { return c / max(Luma(c), 1e-4); }

// Mercer's place on GTA's screen: the hidden ped's origin (his hips), projected by the
// GTA bridge (placement block), and how many UV units one metre is at his distance.
float2 MetreToUV() { return float2(0.5 / (max(ProtoDepth, 0.3) * HostTan.x), 0.5 / (max(ProtoDepth, 0.3) * HostTan.y)); }

// The sample set around him, in metres from his hips (x right, y up) and a weight:
// four rings a little narrower than tall, then two rows on the ground at his feet
// (the ground he stands on says most about his light).
static const int kRingCount = 4;
static const int kRingSteps = 12;
static const int kFeetSteps = 7;
static const int kLightSamples = kRingCount * kRingSteps + 2 * kFeetSteps;
float3 LightSample(int i)
{
    const float fi = float(i);
    if (i < kRingCount * kRingSteps)
    {
        const float ring = floor(fi / float(kRingSteps) + 1e-3);
        const float stepIdx = fi - ring * float(kRingSteps);
        const float r = 0.7 + 0.7 * ring;
        const float a = (stepIdx + 0.5 * ring) * (6.2831853 / float(kRingSteps));
        return float3(cos(a) * r * 0.8, sin(a) * r, 1.0 / (1.0 + 0.5 * r));
    }
    const float k = fi - float(kRingCount * kRingSteps);
    const float row = floor(k / float(kFeetSteps) + 1e-3);
    const float col = k - row * float(kFeetSteps);
    return float3(-1.2 + 0.4 * col, -1.0 - 0.3 * row, 1.5);
}
float2 LightSampleUV(float3 s) { return ProtoScreenUV + float2(s.x, -s.y) * MetreToUV(); }

// Pass 1: GTA's frame at 1/8 size (four bilinear taps = a 4x4 box of each 8x8 block),
// linear, weighted by how close GTA's surface there is to his distance.
float4 PS_LightDown(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    if (!ProtoActive || LightMode == 0 || !ProtoValid)
        return float4(0.0, 0.0, 0.0, 0.0);
    const float2 px = BUFFER_PIXEL_SIZE * 2.0;
    float3 c = ToLinear(tex2Dlod(ReShade::BackBuffer, float4(uv + px * float2(-1.0, -1.0), 0, 0)).rgb);
    c += ToLinear(tex2Dlod(ReShade::BackBuffer, float4(uv + px * float2(1.0, -1.0), 0, 0)).rgb);
    c += ToLinear(tex2Dlod(ReShade::BackBuffer, float4(uv + px * float2(-1.0, 1.0), 0, 0)).rgb);
    c += ToLinear(tex2Dlod(ReShade::BackBuffer, float4(uv + px * float2(1.0, 1.0), 0, 0)).rgb);
    c *= 0.25;
    const float zh = HostDepth(uv);
    // The sky and the far city do not light him; GTA's ground and walls around him do.
    const float w = (zh < 1e6) ? exp(-abs(zh - ProtoDepth) / kLightDepthFalloff) : 0.0;
    return float4(c * w, w);
}

// Pass 2 (1x1): the light around him now, eased into the last estimate.
float4 PS_LightEstimate(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    const float4 prev = tex2Dlod(sLightPrev, float4(0.5, 0.5, 0, 0));
    if (!ProtoActive || LightMode == 0 || !ProtoValid || ProtoDepth < 0.3)
        return prev;  // hold the last estimate while there is nobody to light
    float sumW = 0.0, sumLog = 0.0, sumAll = 0.0;
    float3 sumRgb = float3(0.0, 0.0, 0.0);
    [loop] for (int i = 0; i < kLightSamples; ++i)
    {
        const float3 s = LightSample(i);
        sumAll += s.z;
        const float2 suv = LightSampleUV(s);
        if (any(suv < 0.0) || any(suv > 1.0)) continue;
        const float4 t = tex2Dlod(sLightDown, float4(suv, 0, 1));  // mip 1: 1/16 of GTA's size
        if (t.a < 1e-3) continue;
        const float3 rgb = t.rgb / t.a;
        const float w = t.a * s.z;
        sumW += w;
        sumLog += w * log(max(Luma(rgb), 1e-4));
        sumRgb += w * rgb;
    }
    if (sumW < 1e-3)
        return float4(prev.rgb, prev.a * 0.95);  // nothing of GTA near him in view: keep, trust it less
    const float level = exp(sumLog / sumW);
    const float4 est = float4(UnitLuma(sumRgb / sumW) * level, saturate(sumW / (0.25 * sumAll)));
    if (!(prev.a > 0.0))
        return est;  // first estimate (or a bad one): take it as it is
    const float k = 1.0 - exp(-max(FrameTime, 0.0) / kLightEaseMs);
    return lerp(prev, est, k);
}

// Pass 3 (1x1): keep this frame's estimate for the next.
float4 PS_LightStore(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    return tex2Dlod(sLightNow, float4(0.5, 0.5, 0, 0));
}

// GTA's clock prior: a level and colour from the time of day, the weather and the interior.
void ClockLight(out float gain, out float3 tint, out float day)
{
    const float h = LightClock;
    day = smoothstep(5.0, 7.0, h) * (1.0 - smoothstep(19.5, 21.0, h));
    const float golden = saturate(max(1.0 - abs(h - 6.75) / 1.25, 1.0 - abs(h - 19.75) / 1.25));
    const float cloud = LightWeather.x, fog = LightWeather.y, snow = LightWeather.z, rain = LightWeather.w;
    gain = lerp(kNightGain, 1.0, day);
    gain *= lerp(1.0, 0.70, cloud * day) * lerp(1.0, 0.85, fog) * lerp(1.0, 0.90, rain) * lerp(1.0, 1.08, snow * day);
    tint = lerp(kMoonTint, kSunTint, day);
    tint = lerp(tint, kGoldenTint, golden * (1.0 - cloud) * 0.7);
    tint = lerp(tint, kOvercastTint, cloud * day * 0.6);
    gain = lerp(gain, kInteriorGain, LightInterior);
    tint = lerp(tint, kInteriorTint, LightInterior);
    day *= 1.0 - LightInterior;
}

struct SceneLightResult
{
    float gain;      // linear multiplier for his colour
    float3 tint;     // light colour, luminance 1
    float gScreen;   // the screen estimate's own gain / tint / confidence (debug)
    float3 tScreen;
    float conf;
    float gClock;    // the clock prior's (debug)
    float3 tClock;
};

SceneLightResult SceneLight()
{
    SceneLightResult r;
    float day = 1.0;
    r.gClock = 1.0;
    r.tClock = kWhite;
    if (LightHostValid)
        ClockLight(r.gClock, r.tClock, day);

    const float4 est = tex2Dlod(sLightNow, float4(0.5, 0.5, 0, 0));
    r.conf = (LightMode == 3) ? 0.0 : saturate(est.a);
    const float level = Luma(est.rgb);
    const float floorGain = LightHostValid ? lerp(kScreenGainMin, kDayFloor, day) : kScreenGainMin;
    r.gScreen = clamp(level / max(LightReference, 1e-3), floorGain, kScreenGainMax);
    // GTA's surfaces carry their own colour (green grass, red brick): only part of the
    // average colour around him is taken as the light's.
    r.tScreen = UnitLuma(lerp(kWhite, UnitLuma(est.rgb), kScreenTint));

    const bool useClock = LightHostValid && LightMode != 2;
    const float gBase = useClock ? r.gClock : 1.0;
    const float3 tBase = useClock ? r.tClock : kWhite;
    const float wScreen = (LightMode == 3) ? 0.0 : (useClock ? r.conf * kScreenWeight : r.conf);
    float gain = exp(lerp(log(max(gBase, 1e-3)), log(max(r.gScreen, 1e-3)), wScreen));
    float3 tint = lerp(tBase, r.tScreen, wScreen);
    if (GuestOwnClock && LightHostValid)
    {
        // Prototype already lights him for GTA's hour (its own time of day): keep only how
        // the light where he stands differs from the hour's (shade, lamps, inside).
        gain = exp(wScreen * log(max(r.gScreen, 1e-3) / max(r.gClock, 1e-3)));
        tint = lerp(kWhite, UnitLuma(r.tScreen / max(r.tClock, 1e-3)), wScreen);
    }
    r.gain = lerp(1.0, gain, LightStrength);
    r.tint = UnitLuma(lerp(kWhite, tint, LightStrength));
    return r;
}

// Grades one guest pixel (display colour, coverage, raw guest depth) by the scene light.
float3 Relight(float3 c, float a, float rawDepth, SceneLightResult L)
{
    if (rawDepth <= 1e-6)
        return c;  // the HUD rides with depth 0: never graded
    const float body = smoothstep(0.5, 0.98, a);       // his body is alpha 1, effects lower
    const float amount = lerp(kExtrasRelight, 1.0, body);
    const float night = saturate(1.0 - L.gain);
    float3 lin = ToLinear(c);
    // Prototype's own key light leaves hard lit and shadowed sides; under GTA's night
    // (mostly ambient light) that contrast is softened around his own mean luminance.
    const float mean = GuestBodyLuma.x > 1e-4 ? GuestBodyLuma.x : 0.08;
    const float l = max(Luma(lin), 1e-5);
    const float contrast = lerp(1.0, kNightContrast, night * body);
    lin *= (mean * pow(max(l / mean, 1e-6), contrast)) / l;
    const float l2 = Luma(lin);
    lin = lerp(float3(l2, l2, l2), lin, lerp(1.0, kNightSaturation, night * body));
    return ToDisplay(lin * lerp(1.0, L.gain, amount) * lerp(kWhite, L.tint, amount));
}

// Debug view: each sample as a dot (green = counted, red = not), and three swatches
// top right - the screen estimate (with its confidence bar), the clock prior, the result.
float3 LightDebug(float2 uv, float3 colour, SceneLightResult L)
{
    const float2 pxs = uv / BUFFER_PIXEL_SIZE;
    [loop] for (int i = 0; i < kLightSamples; ++i)
    {
        const float3 s = LightSample(i);
        const float2 suv = LightSampleUV(s);
        if (length(pxs - suv / BUFFER_PIXEL_SIZE) < 3.0)
        {
            const float w = tex2Dlod(sLightDown, float4(saturate(suv), 0, 1)).a;
            colour = lerp(float3(1.0, 0.1, 0.1), float3(0.1, 1.0, 0.2), saturate(w * 2.0));
        }
    }
    const float2 corner = float2(BUFFER_WIDTH - 3.0 * 56.0 - 8.0, 8.0);
    const float2 q = pxs - corner;
    if (q.y >= 0.0 && q.y < 48.0 && q.x >= 0.0 && q.x < 3.0 * 56.0)
    {
        const int box = int(q.x / 56.0);
        if (q.x - 56.0 * float(box) < 48.0)
        {
            const float g = box == 0 ? L.gScreen : (box == 1 ? L.gClock : L.gain);
            const float3 t = box == 0 ? L.tScreen : (box == 1 ? L.tClock : L.tint);
            colour = ToDisplay(saturate(g * t * 0.5));
            if (box == 0 && q.y > 42.0)
                colour = (q.x < 48.0 * L.conf) ? float3(1.0, 1.0, 1.0) : float3(0.0, 0.0, 0.0);
        }
    }
    return colour;
}

float4 PS_Proto(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    const float3 host = tex2D(ReShade::BackBuffer, uv).rgb;
    if (!ProtoActive)
        return float4(host, 1.0);

    // --- Guest-depth reprojection (ProtoDebug 4..8) -------------------------
    // 4 = composite, 5 = coverage/occlusion debug, 6 = host depth, 7 = guest depth,
    // 8 = signed depth difference. All share the ray-march path.
    if (ProtoDebug >= 4 && ProtoDebug <= 8 && ProtoReproject)
    {
        const float3 ray = float3((uv.x * 2.0 - 1.0) * HostTan.x, (1.0 - uv.y * 2.0) * HostTan.y, 1.0);
        float zNear = 0.2, zFar = 200.0;
        if (ProtoDepth > 0.1)
        {
            zNear = max(0.2, ProtoDepth - 12.0);
            zFar = ProtoDepth + 12.0;
        }
        float2 muv;
        float zm;
        // When the guest rendered from GTA's EXACT camera + projection (override active,
        // warp = identity), the mask is already a 1:1 render of GTA's view: sample it
        // directly instead of ray-marching (which was returning garbage off the body).
        const bool identWarp =
            abs(WarpC0.x - 1.0) < 1e-3 && abs(WarpC0.y) < 1e-3 && abs(WarpC0.z) < 1e-3 &&
            abs(WarpC1.x) < 1e-3 && abs(WarpC1.y - 1.0) < 1e-3 && abs(WarpC1.z) < 1e-3 &&
            abs(WarpC2.x) < 1e-3 && abs(WarpC2.y) < 1e-3 && abs(WarpC2.z - 1.0) < 1e-3 &&
            length(WarpT) < 1e-3;
        bool hit;
        if (identWarp)
        {
            muv = uv;
            const float md = tex2D(sProtoDepth, muv).r;
            zm = GuestLinear(md);
            hit = (md < 1.0);
        }
        else
        {
            hit = GuestHit(ray, zNear, zFar, muv, zm);
        }
        const float4 col = hit ? tex2D(sProtoColor, muv) : float4(0.0, 0.0, 0.0, 0.0);
        // Host-depth occlusion (matches Universal Modder's MCPassthrough):
        //   allow = min(DepthBias + SlopeBias * |ddy(zh)|, MaxBias)
        //   visible = zm < zh + allow
        // Both zh (GTA depth) and zm (guest depth) are linear distances in metres,
        // so the guest shows where it is genuinely nearer, with only a bounded
        // grazing-surface tolerance (the ground, whose depth changes fast down the
        // screen, otherwise clips Mercer's feet/lower body).
        const float zh = HostDepth(uv);
        // Occlusion parameters are HARDCODED here on purpose: the ReShade preset pins
        // the host-* uniforms, so the shader is the only place a change takes effect
        // (edit + Reload). kMaxBias is generous so the grazing ground under the feet
        // (whose depth is close to the legs) is forgiven; real occluders are farther.
        const float kDepthBias = 0.02;
        const float kSlopeBias = 0.2;
        const float kMaxBias = 0.15;
        const float kCoincidentTol = 0.12;
        const bool kOcclude = true;  // occlusion ON; projection now matches GTA
        const float allow = min(kDepthBias + kSlopeBias * abs(ddy(zh)), kMaxBias);
        // A host surface at ~the guest's own depth is the coincident host character
        // (the ped we cannot fully remove from GTA's depth prepass), not an occluder.
        const bool coincident = abs(zh - zm) < kCoincidentTol;
        const bool visible = !kOcclude || (hit && (zm < zh + allow || coincident));
        const float cover = (hit && visible) ? col.a : 0.0;
        // His shadow on GTA's surfaces (lighting passthrough on; split: the right half only).
        float3 hostLit = host;
        if (LightMode != 0 && zh < 1e6 && (LightMode != 4 || uv.x >= 0.5))
            hostLit = ToDisplay(ToLinear(host) * (1.0 - kShadowDark * MercerShadow(ray * zh, pos.xy)));   // in linear light, as GTA's own shadows

        // Debug: distinguish GTA depth / Mercer depth / depth difference / rejection.
        if (ProtoDebug == 6)  // GTA depth (near = warm, far = dark)
            return float4(bands(zh), 1.0);
        if (ProtoDebug == 7)  // Mercer (guest) depth
            return float4(hit ? bands(zm) : host * 0.25, 1.0);
        if (ProtoDebug == 8)  // DEBUG: R = host depth (m*0.05), G = guest depth (m*0.05)
        {
            return float4(saturate(zh * 0.05), saturate((hit ? zm : 0.0) * 0.05), 0.0, 1.0);
        }

        if (ProtoDebug == 5)
        {
            const float2 px = BUFFER_PIXEL_SIZE;
            // Base = GTA's own depth (near = bright), so we can see what occludes
            // Mercer and whether the hidden host ped still writes depth.
            const float gl = saturate(1.0 - zh / 60.0);
            float3 out_ = float3(gl, gl, gl) * 0.7 + host * 0.15;
            out_ += cover * float3(0.2, 0.9, 0.2);  // visible reprojected coverage (green)
            out_ += (hit && !visible) ? col.a * float3(1.0, 0.15, 0.15) : 0.0;  // occluded (red)
            // Cyan cross = projected world anchor (impostor point == T_align(proto player)).
            const float2 dc = (uv - ProtoScreenUV) / px;
            const float cross = saturate(step(abs(dc.x), 2.0) + step(abs(dc.y), 2.0));
            out_ = lerp(out_, float3(0.1, 0.8, 1.0), cross);
            // Green box = impostor's screen-space box (old path), for comparison.
            const float2 boxmin = ProtoScreenUV - ProtoMatteHalf * ProtoScale;
            const float2 boxmax = ProtoScreenUV + ProtoMatteHalf * ProtoScale;
            const float onBox = step(abs(uv.x - boxmin.x), px.x) + step(abs(uv.x - boxmax.x), px.x) +
                                step(abs(uv.y - boxmin.y), px.y) + step(abs(uv.y - boxmax.y), px.y);
            out_ = lerp(out_, float3(0.1, 1.0, 0.1), saturate(onBox));
            return float4(out_, 1.0);
        }

        // Mode 4: the guest-depth reprojection, occluded by GTA's depth. With the
        // lighting passthrough on, his colour is graded by GTA's scene light first
        // (split: only on the right half of the screen, for an A/B on him).
        float3 guest = col.rgb;
        if (LightMode != 0)
        {
            SceneLightResult L = SceneLight();
            if (hit && cover > 0.0 && (LightMode != 4 || uv.x >= 0.5))
                guest = Relight(col.rgb, col.a, tex2Dlod(sProtoDepth, float4(muv, 0, 0)).r, L);
            float3 out_ = guest * cover + hostLit * (1.0 - cover);
            if (LightMode == 4 && abs(uv.x - 0.5) < BUFFER_PIXEL_SIZE.x)
                out_ = float3(0.0, 0.0, 0.0);  // the split line
            if (LightMode == 5)
                out_ = LightDebug(uv, out_, L);
            return float4(out_, 1.0);
        }
        return float4(guest * cover + hostLit * (1.0 - cover), 1.0);
    }

    // --- Impostor path (ProtoDebug 0..3, and 4/5 fallback) ------------------
    float2 muv2 = ProtoMatteCenter + (uv - ProtoScreenUV) / max(ProtoScale, 1e-3);
    bool inside = !any(muv2 < 0.0) && !any(muv2 > 1.0);
    if (!ProtoValid)
    {
        muv2 = uv;
        inside = true;
    }
    muv2 = clamp(muv2, 0.0, 1.0);

    const float4 col = tex2D(sProtoColor, muv2);
    const float depth = tex2D(sProtoDepth, muv2).r;
    const float cover = inside ? col.a : 0.0;

    if (ProtoDebug == 1)
        return float4(cover, cover, cover, 1.0);

    if (ProtoDebug == 3)
    {
        if (cover <= 0.0) return float4(host * 0.25, 1.0);
        const float t = saturate((depth - ProtoNearFar.x) / max(ProtoNearFar.y - ProtoNearFar.x, 1e-3));
        return float4(lerp(float3(1.0, 0.45, 0.15), float3(0.15, 0.45, 1.0), t), 1.0);
    }

    if (ProtoDebug == 2)
    {
        const float2 px = BUFFER_PIXEL_SIZE;
        float3 out_ = host * 0.35;
        const float2 boxmin = ProtoScreenUV - ProtoMatteHalf * ProtoScale;
        const float2 boxmax = ProtoScreenUV + ProtoMatteHalf * ProtoScale;
        const float onBox = step(abs(uv.x - boxmin.x), px.x) + step(abs(uv.x - boxmax.x), px.x) +
                            step(abs(uv.y - boxmin.y), px.y) + step(abs(uv.y - boxmax.y), px.y);
        out_ += saturate(onBox) * float3(0.1, 1.0, 0.1);
        const float2 dc = (uv - ProtoScreenUV) / px;
        const float cross = step(abs(dc.x), 1.0) + step(abs(dc.y), 1.0);
        out_ += saturate(cross) * float3(0.1, 0.8, 1.0);
        if (ProtoNativeValid)
        {
            const float2 dn = (uv - ProtoNativeUV) / px;
            const float ncross = step(abs(dn.x), 1.0) + step(abs(dn.y), 1.0);
            out_ += saturate(ncross) * float3(1.0, 0.1, 1.0);
        }
        out_ += cover * col.rgb * 0.4;
        return float4(out_, 1.0);
    }

    // 0: raw colour, coverage-composited (col.rgb is NOT premultiplied).
    return float4(col.rgb * cover + host * (1.0 - cover), 1.0);
}

technique ProtoPassthrough <
    ui_tooltip = "Prototype passthrough. ProtoDebug selects impostor (0-3) or guest_reproject (4-5)."; >
{
    // Lighting passthrough: measure GTA's light around Mercer (cheap; early-out when off).
    pass LightDown
    {
        VertexShader = PostProcessVS;
        PixelShader = PS_LightDown;
        RenderTarget = LightDownTex;  // its mips are made after the pass
    }
    pass LightEstimate
    {
        VertexShader = PostProcessVS;
        PixelShader = PS_LightEstimate;
        RenderTarget = LightNowTex;
    }
    pass LightStore
    {
        VertexShader = PostProcessVS;
        PixelShader = PS_LightStore;
        RenderTarget = LightPrevTex;
    }
    pass Composite
    {
        VertexShader = PostProcessVS;
        PixelShader = PS_Proto;
    }
}
