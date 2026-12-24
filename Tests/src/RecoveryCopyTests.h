#pragma once

namespace SpiralTests
{
    bool TestRecoveryCopyRestoresEverythingUnsaved();
    bool TestRecoveryCopyRejectsDamageAndForeignCopies();
    bool TestRecoveryCopyFailuresKeepTheGoodCopy();
    bool TestAtomicFileKeepsOldBytesUntilReplaced();
    bool TestAbandonedSaveAsCopiesAreTheOnlyFoldersRemoved();
}
