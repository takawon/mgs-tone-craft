// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <juce_core/juce_core.h>

#ifndef MGSTC_DOC_VERSION
#define MGSTC_DOC_VERSION "0.0"
#endif

#ifndef MGSTC_COMMIT_SHA
#define MGSTC_COMMIT_SHA ""
#endif

namespace mgstc::app {

// Editor titles are the editor name only. The version is shown on the
// launcher title bar and in About instead (see versionLabel()).
inline juce::String editorWindowTitle(juce::String title) {
    return title;
}

// "<doc version> (<short SHA>)" for the launcher title and About. The SHA
// part is omitted when the build could not determine it. Debug builds
// append " (Debug Build)".
inline juce::String versionLabel() {
    auto label = juce::String(MGSTC_DOC_VERSION);
    if (juce::String(MGSTC_COMMIT_SHA).isNotEmpty())
        label += " (" + juce::String(MGSTC_COMMIT_SHA) + ")";
#if JUCE_DEBUG
    label += " (Debug Build)";
#endif
    return label;
}

} // namespace mgstc::app
