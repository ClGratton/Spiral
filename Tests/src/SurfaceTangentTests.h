#pragma once

namespace SpiralTests
{
    bool TestGeneratedTangentsMatchAnalyticFrames();
    bool TestOldMeshArtifactsGainTangentsWithoutBeingRewritten();
    bool TestInvalidMeshTangentsAreRejected();
    bool TestSurfaceFlagsFollowMaterialAndTransform();
}
