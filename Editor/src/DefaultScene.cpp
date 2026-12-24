#include "DefaultScene.h"

namespace DefaultScene
{
    namespace
    {
        Engine::MaterialAsset SurfaceMaterial(const char* name, const Engine::Math::Vec3& color,
            float roughness, Engine::AssetHandle surfaceTexture)
        {
            Engine::MaterialAsset material;
            material.Name = name;
            material.BaseColor = color;
            material.Roughness = roughness;
            material.Textures.BaseColor = surfaceTexture;
            return material;
        }

        Engine::Entity AddMesh(Engine::Scene& scene, const char* name, const char* meshName,
            Engine::AssetHandle mesh, Engine::AssetHandle material, bool castsShadows)
        {
            const Engine::Entity entity = scene.CreateEntity(name);
            Engine::MeshRendererComponent renderer;
            renderer.MeshAsset = mesh;
            renderer.MaterialAsset = material;
            renderer.MeshName = meshName;
            renderer.CastsShadows = castsShadows;
            scene.AddMeshRendererComponent(entity, renderer);
            return entity;
        }
    }

    Engine::MaterialAsset CubeMaterial(Engine::AssetHandle surfaceTexture)
    {
        return SurfaceMaterial("Prototype Default", { 0.85f, 0.38f, 0.19f }, 0.5f, surfaceTexture);
    }

    Engine::MaterialAsset FloorMaterial(Engine::AssetHandle surfaceTexture)
    {
        return SurfaceMaterial("Default Floor", { 0.5f, 0.5f, 0.49f }, 0.85f, surfaceTexture);
    }

    Entities Populate(Engine::Scene& scene, const Assets& assets)
    {
        Entities entities;
        entities.PrototypeMesh = AddMesh(scene, "Prototype Mesh", "Prototype Cube",
            assets.CubeMesh, assets.CubeMaterial, true);
        // The cube mesh is 1.5 m wide and centred on its origin.
        scene.SetEntityWorldPosition(entities.PrototypeMesh, { -1.2, 0.75, 0.4 });
        scene.TryGetTransform(entities.PrototypeMesh)->RotationDegrees = { 0.0f, 10.0f, 0.0f };

        // Nothing is below the ground, so its shadow would never be seen, and as a
        // caster it would stretch the shadow map over its whole extent.
        entities.Floor = AddMesh(scene, "Floor", "Floor", assets.FloorMesh, assets.FloorMaterial, false);

        entities.DirectionalLight = scene.CreateEntity("Directional Light");
        Engine::LightComponent sun;
        sun.Type = Engine::LightType::Directional;
        sun.Color = { 1.0f, 0.96f, 0.86f };
        sun.PhotometricValue = 30000.0;
        scene.AddLightComponent(entities.DirectionalLight, sun);
        // The three cube faces the camera sees each get a different share of the sun.
        scene.TryGetTransform(entities.DirectionalLight)->RotationDegrees = { 45.0f, -65.0f, 0.0f };

        entities.PlayerStart = scene.CreateEntity("Player Start");

        scene.AddEnvironmentComponent(scene.CreateEntity("Environment"));

        const Engine::Entity camera = scene.GetMainCameraEntity();
        scene.SetEntityWorldPosition(camera, { 0.3, 1.6, -4.4 });
        scene.TryGetTransform(camera)->RotationDegrees = { 11.0f, -6.0f, 0.0f };
        // Far enough for the ground to reach the horizon.
        Engine::CameraComponent view = scene.GetMainCamera();
        view.Projection.FarClip = 1000.0f;
        scene.SetMainCamera(view);
        return entities;
    }
}
