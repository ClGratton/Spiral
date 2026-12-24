#pragma once

namespace SpiralTests
{
    bool TestApplicationMinimizeLatchesOneUiDecisionAndBacksOff();
    bool TestApplicationShutdownCancelsLayerJobsBeforeJoiningWorkers();
    bool TestLayerStackRollsBackALayerWhoseAttachThrows();
    bool TestAtomicFilePreservesModeFollowsSymlinkedParentAndBoundsTemporaryNames();
    bool TestAtomicFileReadersWaitForReplacementAndBlockedSavesSayWhy();
    bool TestFrameTaskGraphRunsWorkerTasksWhenEveryWorkerIsBusy();
    bool TestJobSystemWaitIdleOutlastsJobCaptureDestruction();
    bool TestJobSystemAccountsForJobAfterItsWorkFinished();
    bool TestProfileScopesCanShareABlock();
    bool TestLongPathsWorkWithoutTheRegistrySetting();
    bool TestDecimalTextReadsTheSameOnEverySystem();
}
