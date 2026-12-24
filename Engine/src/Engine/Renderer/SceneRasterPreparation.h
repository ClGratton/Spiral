#pragma once

#include "Engine/Assets/AssetHandle.h"
#include "Engine/Assets/MaterialAsset.h"
#include "Engine/Core/Base.h"
#include "Engine/Math/Math.h"
#include "Engine/Math/WorldGrid.h"
#include "Engine/Renderer/ClusteredLightGrid.h"
#include "Engine/Renderer/SceneDebugVisualization.h"
#include "Engine/Renderer/SceneSkyAtmosphere.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/SceneRenderSnapshot.h"

#include <cstddef>
#include <string>
#include <vector>

namespace Engine
{
    class ArtifactResolverSnapshot;

    // One material slot of one scene mesh: a mesh with several materials is several instances
    // that share the transform and draw disjoint primitives.
    struct SceneRasterInstance
    {
        EntityId SourceEntity = kInvalidEntityId;
        AssetHandle MeshAsset = kInvalidAssetHandle;
        AssetHandle MaterialAsset = kInvalidAssetHandle;
        Math::SectorLocalPosition Position;
        Math::DVec3 TranslationOrigin;
        Math::SectorLocalPosition TranslationOriginPosition;
        Math::Vec3 CameraRelativePosition;
        Math::Mat4 CameraRelativeModel;
        Math::Mat4 ModelViewProjection;
        Math::Mat4 NormalTransform;
        Math::Mat4 ModelView;
        Math::Mat4 NormalViewTransform;
        bool CastsShadows = true;
        // Frame-local row zero is always the default/error material and never
        // aliases a persistent asset, entity, or future visibility ID.
        u32 MaterialId = 0;
        u32 MaterialSlot = 0;
        u32 MaterialSlotCount = 1;

        // Slot 0 also draws every primitive whose slot has no material of its own.
        bool DrawsMaterialSlot(u32 primitiveSlot) const
        {
            return primitiveSlot == MaterialSlot || (MaterialSlot == 0 && primitiveSlot >= MaterialSlotCount);
        }
    };

    struct SceneMaterialRow
    {
        u32 Id = 0;
        AssetHandle SourceAsset = kInvalidAssetHandle;
        MaterialAsset Material;
        u64 CatalogGeneration = 0;
        bool IsError = true;
    };

    struct SceneRasterFrame
    {
        enum class Availability
        {
            Ready,
            ShaderPipelinePending,
            ShaderPipelineUnavailable
        };

        u64 SnapshotFrameIndex = 0;
        Math::DVec3 TranslationOrigin;
        bool HasValidView = false;
        // ndc depth = ProjectionDepthScale + ProjectionDepthOffset / viewZ for
        // the prepared perspective view (zero when the view is invalid).
        float ProjectionDepthScale = 0.0f;
        float ProjectionDepthOffset = 0.0f;
        // ndc x and y = scale * view x and y / viewZ.
        float ProjectionScaleX = 0.0f;
        float ProjectionScaleY = 0.0f;
        u32 IssuedDrawCount = 0;
        Availability RasterAvailability = Availability::Ready;
        std::string Diagnostic;
        ClusteredLightGrid LightGrid;
        SceneSkyAtmosphereFrame SkyAtmosphere;
        // Editor/debug settings are one immutable preparation input just like
        // the Scene and artifact catalog. A later live toggle affects only the
        // next prepared frame.
        SceneDebugVisualizationSettings DebugVisualization;
        u64 DebugVisualizationGeneration = 0;
        // Exact immutable asset/material generation used by preparation and
        // every later GPU resolution for this frame.
        Ref<const ArtifactResolverSnapshot> ArtifactResolvers;
        u64 MaterialCatalogGeneration = 0;
        std::vector<SceneMaterialRow> MaterialRows;
        std::vector<SceneRasterInstance> Instances;
    };

    bool BuildSceneNormalTransform(const Math::Vec3& scale,
        const Math::Vec3& rotationDegrees, Math::Mat4& outTransform);
    SceneRasterFrame PrepareSceneRasterFrame(const SceneRenderSnapshot& snapshot, size_t viewIndex = 0);
}
