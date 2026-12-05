// The tabbed Preferences window. It edits a copy; OK and Apply hand it back.
#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include <functional>
#include <classic_look/classic_look.h>
#include "Prefs.h"

namespace preferences
{
// A tab page: rows stacked from the top.
class Page : public juce::Component
{
public:
    void heading (const juce::String& text)
    {
        auto* l = static_cast<juce::Label*> (add (new juce::Label ({}, text), 22));
        l->setFont (classic::font (true));
    }

    void note (const juce::String& text, int height = 20)
    {
        auto* l = static_cast<juce::Label*> (add (new juce::Label ({}, text), height));
        l->setFont (classic::font());
        l->setJustificationType (juce::Justification::topLeft);
    }

    void check (const juce::String& text, bool& value)
    {
        auto* b = static_cast<juce::ToggleButton*> (add (new juce::ToggleButton (text), 22));
        b->setToggleState (value, juce::dontSendNotification);
        b->onClick = [b, &value] { value = b->getToggleState(); };
    }

    void choice (const juce::String& text, const juce::StringArray& names, const juce::Array<int>& values, int& value)
    {
        auto* row = new ChoiceRow (text);
        row->box.addItemList (names, 1);
        row->box.setSelectedId (juce::jmax (0, values.indexOf (value)) + 1, juce::dontSendNotification);
        row->box.onChange = [row, values, &value] { value = values[row->box.getSelectedId() - 1]; };
        add (row, 26);
    }

    juce::Component* add (juce::Component* c, int height)
    {
        rows.add (c);
        heights.add (height);
        addAndMakeVisible (c);
        return c;
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (12, 10);
        for (int i = 0; i < rows.size(); ++i)
        {
            rows[i]->setBounds (r.removeFromTop (heights[i]));
            r.removeFromTop (2);
        }
    }

private:
    struct ChoiceRow : public juce::Component
    {
        explicit ChoiceRow (const juce::String& text) : label ({}, text)
        {
            label.setFont (classic::font());
            addAndMakeVisible (label);
            addAndMakeVisible (box);
        }
        void resized() override
        {
            auto r = getLocalBounds().reduced (0, 2);
            label.setBounds (r.removeFromLeft (160));
            box.setBounds (r.removeFromLeft (170));
        }
        juce::Label label;
        juce::ComboBox box;
    };

    juce::OwnedArray<juce::Component> rows;
    juce::Array<int> heights;
};

struct Callbacks
{
    std::function<void (const Prefs&)> apply;
    std::function<void()> clearCache, close;
};

class Content : public juce::Component
{
public:
    Content (const Prefs& initial, juce::AudioDeviceManager& devices, Callbacks c)
        : prefs (initial), callbacks (std::move (c)),
          audio (devices, 0, 0, 0, 2, false, false, true, false)
    {
        general.heading ("Files");
        general.check ("Ask before moving files to the Recycle Bin or Trash", prefs.confirmDelete);
        general.heading ("At startup");
        general.check ("Restore the window size and position", prefs.rememberWindow);
        general.check ("Reopen the last selected folder", prefs.rememberFolder);

        view.heading ("Columns");
        view.check ("Type", prefs.showType);
        view.check ("Length", prefs.showLength);
        view.check ("BPM", prefs.showBpm);
        view.check ("Key", prefs.showKey);
        view.check ("Tuning", prefs.showTuning);
        view.check ("Folder", prefs.showFolder);
        view.heading ("Display");
        view.check ("Folder column shows the path from the added folder", prefs.folderPath);
        view.choice ("Row size", { "Compact", "Medium", "Large" }, { 18, 22, 26 }, prefs.rowHeight);
        camelot = prefs.camelot ? 1 : 0;
        view.choice ("Key names", { "Musical (A min)", "Camelot (8A)" }, { 0, 1 }, camelot);
        view.check ("Mark estimated values with ~", prefs.showEstimateMarks);

        playback.heading ("Preview");
        playback.check ("Play a sample as soon as it is selected", prefs.autoPreview);
        playback.check ("Loop", prefs.loop);
        playback.heading ("Audio device (changes take effect immediately)");
        audioView.setViewedComponent (&audio, false);
        audioView.setScrollBarsShown (true, false);
        playback.add (new juce::Component(), 200)->addAndMakeVisible (audioView);

        libraryPage.heading ("Scanning");
        libraryPage.check ("Include subfolders", prefs.subfolders);
        libraryPage.check ("List synth presets", prefs.presets);
        libraryPage.check ("Include hidden files", prefs.hiddenFiles);
        libraryPage.note ("The library is rescanned when these change.");

        analysisPage.heading ("Estimate from audio");
        analysisPage.check ("BPM", prefs.analyseBpm);
        analysisPage.check ("Key", prefs.analyseKey);
        analysisPage.check ("Tuning", prefs.analyseTuning);
        analysisPage.choice ("Analyse up to", { "30 seconds", "60 seconds", "2 minutes" }, { 30, 60, 120 },
                             prefs.analyseSeconds);
        analysisPage.note ("Values written in filenames are always read.");
        analysisPage.heading ("Cache");
        auto* clear = new juce::TextButton ("Clear Cache and Rescan");
        clear->onClick = [this] { callbacks.clearCache(); };
        auto* holder = analysisPage.add (new juce::Component(), 26);
        holder->addAndMakeVisible (cacheButtons.add (clear));
        clear->setBounds (0, 0, 180, 24);

        const auto face = classic::pal().face;
        tabs.addTab ("General", face, &general, false);
        tabs.addTab ("View", face, &view, false);
        tabs.addTab ("Themes", face, &themesPage, false);
        tabs.addTab ("Playback", face, &playback, false);
        tabs.addTab ("Library", face, &libraryPage, false);
        tabs.addTab ("Analysis", face, &analysisPage, false);
        tabs.setTabBarDepth (24);
        tabs.setOutline (0);
        addAndMakeVisible (tabs);

        for (auto* b : { &ok, &cancel, &applyButton }) addAndMakeVisible (b);
        ok.onClick = [this] { apply(); callbacks.close(); };
        cancel.onClick = [this] { callbacks.close(); };
        applyButton.onClick = [this] { apply(); };
        setSize (460, 430);
    }

    void paint (juce::Graphics& g) override { g.fillAll (classic::pal().face); }

    void lookAndFeelChanged() override
    {
        for (int i = 0; i < tabs.getNumTabs(); ++i) tabs.setTabBackgroundColour (i, classic::pal().face);
        repaint();
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (8);
        auto buttons = r.removeFromBottom (32).withTrimmedTop (8);
        applyButton.setBounds (buttons.removeFromRight (80));
        buttons.removeFromRight (6);
        cancel.setBounds (buttons.removeFromRight (80));
        buttons.removeFromRight (6);
        ok.setBounds (buttons.removeFromRight (80));
        tabs.setBounds (r);

        audioView.setBounds (0, 0, r.getWidth() - 24, 200);
        audio.setSize (audioView.getWidth() - 18, juce::jmax (200, audio.getHeight()));
    }

private:
    void apply()
    {
        prefs.camelot = camelot == 1;
        prefs.setThemeChoice (theme);
        callbacks.apply (prefs);
    }

    Prefs prefs;
    Callbacks callbacks;
    int camelot = 0;
    juce::AudioDeviceSelectorComponent audio;
    juce::Viewport audioView;
    juce::OwnedArray<juce::Component> cacheButtons;
    Page general, view, playback, libraryPage, analysisPage;
    classic::ThemeChoice theme { prefs.themeChoice() }; // edited by the Themes tab
    classic::ThemeTab themesPage { theme, { "kick.wav", "snare.wav", "pad_Am.wav" } };
    juce::TabbedComponent tabs { juce::TabbedButtonBar::TabsAtTop };
    juce::TextButton ok { "OK" }, cancel { "Cancel" }, applyButton { "Apply" };
};

class Window : public juce::DocumentWindow
{
public:
    Window (const Prefs& prefs, juce::AudioDeviceManager& devices, Callbacks callbacks, juce::Component& centreOn)
        : juce::DocumentWindow ("Preferences", classic::pal().face, closeButton), close (callbacks.close)
    {
        setUsingNativeTitleBar (false);
        setTitleBarHeight (22);
        setTitleBarTextCentred (false);
        setContentOwned (new Content (prefs, devices, std::move (callbacks)), true);
        centreAroundComponent (&centreOn, getWidth(), getHeight());
        setVisible (true);
        enterModalState (true);
    }

    void closeButtonPressed() override { close(); }
    bool keyPressed (const juce::KeyPress& key) override
    {
        if (key != juce::KeyPress::escapeKey) return false;
        close();
        return true;
    }
    void lookAndFeelChanged() override
    {
        juce::DocumentWindow::lookAndFeelChanged();
        setBackgroundColour (classic::pal().face);
    }

private:
    std::function<void()> close;
};
} // namespace preferences
