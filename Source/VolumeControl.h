// Preview volume: a decibel slider with a readout and a mute button.
#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <classic_look/classic_look.h>

class VolumeControl : public juce::Component
{
public:
    static constexpr double silent = -60.0, loudest = 6.0;
    std::function<void (float)> onGainChange; // linear gain

    VolumeControl()
    {
        slider.setSliderStyle (juce::Slider::LinearHorizontal);
        slider.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
        juce::NormalisableRange<double> range (silent, loudest, 0.5);
        range.setSkewForCentre (-15.0); // more travel for the levels people actually use
        slider.setNormalisableRange (range);
        slider.setDoubleClickReturnValue (true, 0.0);
        slider.setTooltip ("Preview volume. Double-click for 0 dB. Above 0 dB, loud samples can distort.");
        slider.onValueChange = [this]
        {
            mute.setToggleState (false, juce::dontSendNotification); // moving the slider unmutes
            update();
        };

        mute.setClickingTogglesState (true);
        mute.setWantsKeyboardFocus (false);
        mute.setTooltip ("Silence previews without losing the level");
        mute.onClick = [this] { update(); };

        for (auto* l : { &label, &readout }) l->setFont (classic::font());
        readout.setJustificationType (juce::Justification::centredRight);
        for (auto* c : std::initializer_list<juce::Component*> { &label, &slider, &readout, &mute })
            addAndMakeVisible (c);
        update();
    }

    void restore (double decibels, bool muted)
    {
        slider.setValue (decibels, juce::dontSendNotification);
        mute.setToggleState (muted, juce::dontSendNotification);
        update();
    }

    double getDecibels() const { return slider.getValue(); }
    bool isMuted() const { return mute.getToggleState(); }

    void resized() override
    {
        auto r = getLocalBounds();
        mute.setBounds (r.removeFromRight (52));
        r.removeFromRight (4);
        readout.setBounds (r.removeFromRight (66));
        label.setBounds (r.removeFromLeft (56));
        slider.setBounds (r);
    }

private:
    void update()
    {
        const double db = slider.getValue();
        const bool quiet = db <= silent;
        readout.setText (isMuted() ? juce::String ("Muted")
                           : quiet ? juce::String ("Off")
                                   : (db > 0 ? "+" : "") + juce::String (db, 1) + " dB",
                         juce::dontSendNotification);
        slider.setAlpha (isMuted() ? 0.45f : 1.0f);
        if (onGainChange != nullptr)
            onGainChange (isMuted() || quiet ? 0.0f : juce::Decibels::decibelsToGain ((float) db));
    }

    juce::Label label { {}, "Volume:" }, readout;
    juce::Slider slider;
    juce::TextButton mute { "Mute" };
};
