#pragma once

namespace SpiralTests
{
    bool TestExposureMeterReadsKnownLuminancePatterns();
    bool TestExposureMeterIgnoresWhatIsNotTheScene();
    bool TestAutomaticExposureConvergesAlikeAtAnyFrameRate();
    bool TestAutomaticExposureCutsHoldsAndLimits();
    bool TestAutomaticExposureSettings();
    bool TestSceneExposureShadersCompileWithTheirLayout();
}
