#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

namespace desktop {

// Slider values don't change until JUCE finishes its numeric text editor.
// Merely focusing the box or selecting its text must not block departure.
[[nodiscard]] inline bool hasPendingSliderText(const juce::Slider& slider) {
    for(const auto* child:slider.getChildren())
        if(const auto* label=dynamic_cast<const juce::Label*>(child);label && label->isBeingEdited() &&
           label->getText(true)!=label->getText(false)) return true;
    return false;
}
}
