#pragma once

namespace SpiralTests
{
    bool TestRecoveryCopyRestoresEverythingUnsaved();
    bool TestRecoveryCopyReadsNumbersTheSameOnEverySystem();
    bool TestRecoveryCopyOpensEarlierFormatsAndLongPaths();
    bool TestRecoveryCopyRejectsDamageAndForeignCopies();
    bool TestRecoveryCopyFailuresKeepTheGoodCopy();
    bool TestAtomicFileKeepsOldBytesUntilReplaced();
    bool TestAbandonedSaveAsCopiesAreTheOnlyFoldersRemoved();
}
