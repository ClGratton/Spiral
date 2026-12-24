#pragma once

namespace SpiralTests
{
    bool TestRecoveryCopyRestoresEverythingUnsaved();
    bool TestRecoveryCopyOpensEarlierFormatsAndLongPaths();
    bool TestRecoveryCopyRejectsDamageAndForeignCopies();
    bool TestRecoveryCopyFailuresKeepTheGoodCopy();
    bool TestAtomicFileKeepsOldBytesUntilReplaced();
}
