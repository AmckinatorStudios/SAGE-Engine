#pragma once

namespace sage::editor {

// Both prompts use the host's popup level. Opening the second replaces the
// first before its appearing frame can finish. Keep one owner of that level;
// after dismissal the next prompt may open on the following frame.
template <class DrawCrash, class DrawRecovery>
void DrawStartupPrompts(bool crashPending, bool recoveryPending,
                       DrawCrash drawCrash, DrawRecovery drawRecovery) {
    if (crashPending) drawCrash();
    else if (recoveryPending) drawRecovery();
}

} // namespace sage::editor
