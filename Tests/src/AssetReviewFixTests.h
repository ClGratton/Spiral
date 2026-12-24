#pragma once

namespace SpiralTests
{
    bool TestAssetRegistryRejectsUnsaveableMetadataAndNormalizesLinearly();
    bool TestAssetWatcherUsesExplicitProjectRootAndReportsEveryTransition();
    bool TestAssetWatcherScalesLinearlyWithAssetCount();
    bool TestGltfImporterRejectsUnsupportedEncodingsAndEscapingBuffers();
    bool TestGltfImportPlacesEveryNodeAndKeepsEarlierImports();
    bool TestMeshAndTextureArtifactsRejectDeclaredCountsTheFileCannotSupply();
    bool TestMeshAndTextureArtifactStoresPublishAtomicallyAcrossProcesses();
    bool TestMaterialAssetSavesNonFiniteAndPreciseValuesRoundTripExactly();
    bool TestProjectTextFilesHoldEveryValueOnEverySystem();
}
