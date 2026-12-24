#pragma once

namespace SpiralTests
{
    bool TestAssetRegistryRejectsUnsaveableMetadataAndNormalizesLinearly();
    bool TestAssetWatcherUsesExplicitProjectRootAndReportsEveryTransition();
    bool TestAssetWatcherScalesLinearlyWithAssetCount();
    bool TestGltfImporterRejectsUnsupportedEncodingsAndEscapingBuffers();
    bool TestGltfImportPlacesEveryNodeAndKeepsEarlierImports();
    bool TestCopiedProjectsKeepTheirOwnImports();
    bool TestProjectsFromBeforeOwnTheirImportsAfterOpening();
    bool TestInterruptedImportsLeaveTheProjectAsItWas();
    bool TestSavingRemovesOnlyImportsNobodyUses();
    bool TestMeshAndTextureArtifactsRejectDeclaredCountsTheFileCannotSupply();
    bool TestMeshAndTextureArtifactStoresPublishAtomicallyAcrossProcesses();
    bool TestMaterialAssetSavesNonFiniteAndPreciseValuesRoundTripExactly();
    bool TestProjectTextFilesHoldEveryValueOnEverySystem();
}
