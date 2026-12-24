#pragma once

namespace SpiralTests
{
    bool TestFabZipStagingSinkWritesOwnerOnlyExactTrees();
    bool TestFabImportControllerImportsFolderZipAndGlbPackages();
    bool TestFabImportControllerClassifiesReimportReplacementAndConflict();
    bool TestFabImportControllerRejectsHostilePackagesWithoutChangingTheProject();
    bool TestFabImportControllerValidatesAndBindsProvenance();
    bool TestFabImportControllerCancelsAtEveryHookAndInjectsCommitFailures();
    bool TestFabImportControllerCommitsEveryMaterialAtOnce();
    bool TestFabImportControllerRejectsStaleBasesAndAssignmentMismatches();
    bool TestFabImportControllerStateMachineMatchesModel();
    bool TestFabImportControllerWorksInLongProjectPaths();
}
