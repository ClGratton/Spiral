#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Renderer/FramePacingPolicy.h"
#include "Engine/Renderer/PresentationPolicy.h"

// The changed/saved decision and the answer to the "save first?" question, free of
// ImGui and EditorLayer so tests can drive them.
namespace EditorUnsaved
{
    // What Save would write, as seen by the Editor: the history position (Scene,
    // assets, materials, color and scene-rendering settings) plus the two project
    // settings that are edited outside the history. Camera navigation and selection
    // create no history entry, so they do not count.
    struct ProjectMark
    {
        Engine::u64 HistoryRevision = 0;
        Engine::FramePacingPolicy FramePacing;
        Engine::PresentationPolicy Presentation = Engine::PresentationPolicy::Synchronized;
    };

    inline bool SameProjectMark(const ProjectMark& first, const ProjectMark& second)
    {
        return first.HistoryRevision == second.HistoryRevision && first.FramePacing.Mode == second.FramePacing.Mode
            && first.FramePacing.SmoothTargetFramesPerSecond == second.FramePacing.SmoothTargetFramesPerSecond
            && first.Presentation == second.Presentation;
    }

    enum class Answer { Save, DontSave, Cancel };

    // Whether the action that replaces or closes the project may go ahead. A failed
    // save never does.
    template <class Save>
    bool MayProceed(Answer answer, Save&& save)
    {
        if (answer == Answer::Save)
            return save();
        return answer == Answer::DontSave;
    }
}
