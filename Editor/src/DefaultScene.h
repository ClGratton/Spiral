#pragma once

#include "Engine/Assets/AssetHandle.h"
#include "Engine/Assets/MaterialAsset.h"
#include "Engine/Scene/Scene.h"

namespace DefaultScene
{
    struct Assets
    {
        Engine::AssetHandle CubeMesh = Engine::kInvalidAssetHandle;
        Engine::AssetHandle CubeMaterial = Engine::kInvalidAssetHandle;
        Engine::AssetHandle FloorMesh = Engine::kInvalidAssetHandle;
        Engine::AssetHandle FloorMaterial = Engine::kInvalidAssetHandle;
    };

    struct Entities
    {
        Engine::Entity PrototypeMesh;
        Engine::Entity Floor;
        Engine::Entity DirectionalLight;
        Engine::Entity PlayerStart;
    };

    Engine::MaterialAsset CubeMaterial(Engine::AssetHandle surfaceTexture);
    Engine::MaterialAsset FloorMaterial(Engine::AssetHandle surfaceTexture);

    // Fills a new scene: sunlit ground at y=0, a cube standing beside the origin
    // (imported models are placed on the origin), and a camera that sees both.
    Entities Populate(Engine::Scene& scene, const Assets& assets);
}
