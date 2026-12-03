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

// GTA window depth [0,1] -> linear view-space distance (m).
float HostLinear(float d)
{
    const float n = HostPlanes.x, f = HostPlanes.y;
    float z;
    if (HostReversedZ)
        z = d > 0.0 ? n * f / (n + d * (f - n)) : 1e9;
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
                const float zk = GuestLinear(tex2Dlod(sProtoDepth, float4(nk * 0.5 + 0.5, 0, 0)).r);
                if (zk > 1e8) break;
                suv = float2(nk.x * 0.5 + 0.5, 0.5 - nk.y * 0.5);
                zg = zk;
            }
            muv = suv;
            zm = zg;
            return true;
        }
    }
    return false;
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

        // Mode 4: the true guest-depth reprojection (no occlusion yet).
        return float4(col.rgb * cover + host * (1.0 - cover), 1.0);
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
    pass
    {
        VertexShader = PostProcessVS;
        PixelShader = PS_Proto;
    }
}
