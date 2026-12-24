#pragma once

namespace SpiralTests
{
    bool TestFabGltfPrepareBakesGeometryAgainstIndependentOracles();
    bool TestFabGltfPrepareMapsMaterialsTexturesRolesAndColorSpaces();
    bool TestFabGltfPrepareAcceptsOptionalContentAndNamesWhatIsLost();
    bool TestFabGltfPrepareRejectsUnsupportedAndHostilePackagesWithoutOutput();
    bool TestFabGltfImportsEveryMaterialOfAModel();
    bool TestGltfImportersBringSurfaceDetailThrough();
    bool TestFabGltfCookStagesDeterministicGenerationsAndStableIdentities();
    bool TestFabGltfCandidateConstructionIsFailureAtomicAndPreservesOldResolvers();
}
