#pragma once

namespace SpiralTests
{
    bool TestFabGltfPrepareBakesGeometryAgainstIndependentOracles();
    bool TestFabGltfPrepareMapsMaterialsTexturesRolesAndColorSpaces();
    bool TestFabGltfPrepareRejectsUnsupportedAndHostilePackagesWithoutOutput();
    bool TestGltfImportersBringSurfaceDetailThrough();
    bool TestFabGltfCookStagesDeterministicGenerationsAndStableIdentities();
    bool TestFabGltfCandidateConstructionIsFailureAtomicAndPreservesOldResolvers();
}
