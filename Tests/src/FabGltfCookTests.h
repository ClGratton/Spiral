#pragma once

namespace SpiralTests
{
    bool TestFabGltfPrepareBakesGeometryAgainstIndependentOracles();
    bool TestFabGltfPrepareMapsMaterialsTexturesRolesAndColorSpaces();
    bool TestFabGltfPrepareRejectsUnsupportedAndHostilePackagesWithoutOutput();
    bool TestFabGltfImportsEveryMaterialOfAModel();
    bool TestGltfImportersBringSurfaceDetailThrough();
    bool TestFabGltfCookStagesDeterministicGenerationsAndStableIdentities();
    bool TestFabGltfCandidateConstructionIsFailureAtomicAndPreservesOldResolvers();
}
