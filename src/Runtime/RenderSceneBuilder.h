#pragma once

#include "Renderer/RenderScene.h"
#include "Scene/Entity.h"

class Scene;

RenderScene buildRenderScene(const Scene& scene, Entity selected = {});
