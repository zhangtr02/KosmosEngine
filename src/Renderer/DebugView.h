#pragma once

// Shared by C++ and Slang. The view belongs to a render request, never to the scene asset.
enum class DebugView : int
{
    Lit,
    BaseColor,
    WorldNormal,
    GeometricNormal,
    Roughness,
    Metallic,
    MaterialAO,
    Emissive,
    UV,
    LinearDepth,
    ShadowCascades,
    ShadowVisibility,
    LightCount,
    SSAO,
    SSR,
    SSRConfidence,
    ObjectID,
    Velocity
};

// These views replace the output of Forward. Buffer previews keep the lit HDR image.
inline bool isSurfaceView(DebugView view)
{
    return view >= DebugView::BaseColor && view <= DebugView::LightCount;
}
