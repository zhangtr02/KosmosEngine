#pragma once

#include "Renderer/RenderScene.h"
#include "Scene/Entity.h"

class Scene;
struct RenderTransforms;

RenderScene buildRenderScene(const Scene& scene, const RenderTransforms& transforms,
                             Entity selected = {});
