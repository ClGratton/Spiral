#pragma once

#include "Engine/Core/Timestep.h"
#include "Engine/Scene/Components.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/SceneRenderSnapshot.h"

#include <filesystem>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Engine
{
    struct SceneEntity
    {
        Entity EntityHandle;
        std::string Name;
        TransformComponent Transform;
        std::optional<CameraComponent> Camera;
        std::optional<LightComponent> Light;
        std::optional<MeshRendererComponent> MeshRenderer;
        // The first entity in GetEntities() order that has one sets the Scene's sky.
        std::optional<SceneEnvironmentComponent> Environment;
    };

    class Scene
    {
    public:
        explicit Scene(
            std::string name = "Untitled Scene",
            Math::WorldGridPolicy worldGridPolicy = {});

        void OnUpdate(Timestep timestep);
        const std::string& GetName() const { return m_Name; }
        const Math::WorldGridPolicy& GetWorldGridPolicy() const { return m_WorldGridPolicy; }
        SceneRenderSnapshot ExtractRenderSnapshot(u64 frameIndex, const CameraView& renderView) const;

        // Returns an invalid Entity, consuming no id, when the id space is
        // exhausted (the counter never wraps, so ids are never reused).
        Entity CreateEntity(std::string name = "Entity");
        bool DestroyEntity(Entity entity);
        // Reinserts a complete entity under the id it carries, at `index` in
        // GetEntities() order (which is also the save order); the overload without
        // an index appends. It restores a destroyed entity exactly and pastes a copy
        // taken from another Scene. The request fails, leaving the Scene unchanged,
        // when the id is invalid or already used, the index is past the end, or any
        // component violates the invariants SetEntityTransform, AddCameraComponent
        // and AddLightComponent enforce. The next-id counter moves above the id and
        // is never lowered (the largest id has no successor, so restoring it
        // leaves the counter alone; the counter reaching the largest id means the
        // id space is exhausted). The main-camera designation is never changed: after
        // restoring a destroyed main camera the caller reapplies it with
        // SetMainCameraEntity, because DestroyEntity may have promoted another camera.
        bool RestoreEntity(const SceneEntity& entity, size_t index);
        bool RestoreEntity(const SceneEntity& entity);
        // Appends a copy of every component of `source` under the next unused id
        // with the supplied name. Fails without consuming an id when `source` is
        // unknown, no id is left, or the copy would violate the RestoreEntity
        // invariants. Like RestoreEntity it never changes the main camera.
        Entity CloneEntity(Entity source, std::string name);
        bool TryGetEntityIndex(Entity entity, size_t& outIndex) const;
        bool IsEntityValid(Entity entity) const;
        Entity FindEntityByName(std::string_view name) const;
        const std::vector<SceneEntity>& GetEntities() const { return m_Entities; }
        // The returned record is for editing components and the name. Its
        // EntityHandle indexes the Scene's id lookup and must not be modified.
        SceneEntity* TryGetEntity(Entity entity);
        const SceneEntity* TryGetEntity(Entity entity) const;
        TransformComponent* TryGetTransform(Entity entity);
        const TransformComponent* TryGetTransform(Entity entity) const;
        // Replaces a complete transform only when it is valid for this Scene's
        // world-grid policy. Camera-bearing entities keep their unit-scale
        // invariant. Failed requests leave the existing transform unchanged.
        bool SetEntityTransform(Entity entity, const Math::SectorLocalPosition& position,
            const Math::Vec3& rotationDegrees, const Math::Vec3& scale);
        bool SetEntityWorldPosition(Entity entity, const Math::DVec3& position);
        bool SetEntityWorldPositionAxis(Entity entity, u32 axis, double position);
        bool SetEntitySectorLocalPosition(Entity entity, const Math::SectorLocalPosition& position);
        bool TryGetEntityApproximateWorldPosition(Entity entity, Math::DVec3& outPosition) const;
        // Fails (nullptr, no change) when the entity is unknown or non-unit-scale,
        // or the camera is not IsValidCameraComponent.
        CameraComponent* AddCameraComponent(Entity entity, const CameraComponent& camera = {});
        CameraComponent* TryGetCameraComponent(Entity entity);
        const CameraComponent* TryGetCameraComponent(Entity entity) const;
        // Removing the main camera's component leaves the Scene without a main
        // camera (nothing is promoted, unlike DestroyEntity) and that state is
        // saved and reloaded as is; the cached GetMainCamera() value is kept.
        bool RemoveCameraComponent(Entity entity);
        LightComponent* AddLightComponent(Entity entity, const LightComponent& light = {});
        LightComponent* TryGetLightComponent(Entity entity);
        const LightComponent* TryGetLightComponent(Entity entity) const;
        // Replaces an already-attached light only when the complete typed value
        // is valid. This deliberately does not create or remove components.
        bool SetLightComponent(Entity entity, const LightComponent& light);
        bool RemoveLightComponent(Entity entity);
        // Adds or replaces. Fails (nullptr, no change) when the entity is unknown or
        // the value is not IsValidSceneEnvironmentComponent.
        SceneEnvironmentComponent* AddEnvironmentComponent(Entity entity, const SceneEnvironmentComponent& environment = {});
        // The entity whose environment is in use, or an invalid Entity.
        Entity GetEnvironmentEntity() const;
        MeshRendererComponent* AddMeshRendererComponent(Entity entity, const MeshRendererComponent& meshRenderer = {});
        MeshRendererComponent* TryGetMeshRendererComponent(Entity entity);
        const MeshRendererComponent* TryGetMeshRendererComponent(Entity entity) const;
        bool RemoveMeshRendererComponent(Entity entity);

        Entity GetMainCameraEntity() const { return m_MainCameraEntity; }
        bool SetMainCameraEntity(Entity entity);
        const TransformComponent& GetMainCameraTransform() const;
        const CameraComponent& GetMainCamera() const { return m_MainCamera; }
        bool SetMainCameraTransform(const TransformComponent& transform);
        // Replaces the cached main camera and the main camera entity's component.
        // Returns false, changing nothing, when the camera is not
        // IsValidCameraComponent.
        bool SetMainCamera(const CameraComponent& camera);

        bool SaveToFile(const std::filesystem::path& path) const;
        static bool LoadFromFile(const std::filesystem::path& path, Scene& outScene);
        // The file format without the file; path only names the text in messages.
        bool WriteText(std::string& outText, const std::filesystem::path& path) const;
        static bool ReadText(std::istream& input, const std::filesystem::path& path, Scene& outScene);

    private:
        SceneEntity* FindEntityStorage(Entity entity);
        const SceneEntity* FindEntityStorage(Entity entity) const;
        void SyncMainCameraCacheFromEntity();
        Entity CreateEntityWithId(EntityId id, std::string name);
        bool InsertEntity(SceneEntity&& entity, size_t index);
        // Re-points the id lookup at every entity from `first` on after an
        // insertion or removal shifted their positions.
        void RebuildEntityIndexFrom(size_t first);

    private:
        std::string m_Name;
        Math::WorldGridPolicy m_WorldGridPolicy;
        std::vector<SceneEntity> m_Entities;
        // id -> position in m_Entities: every lookup is O(1) instead of a scan.
        std::unordered_map<EntityId, size_t> m_EntityIndexById;
        EntityId m_NextEntityId = 1;
        Entity m_MainCameraEntity;
        CameraComponent m_MainCamera;
    };
}
