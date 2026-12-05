// User preferences, stored in the settings file.
#pragma once
#include <classic_look/classic_look.h>

struct Prefs
{
    // General
    bool confirmDelete = true, rememberWindow = true, rememberFolder = true;
    // View
    bool showType = true, showLength = true, showBpm = true, showKey = true, showTuning = true,
         showFolder = true, folderPath = false,
         showEstimateMarks = true, camelot = false;
    int rowHeight = 18;
    juce::String theme { "classic" };
    bool darkMode = false;
    juce::String colour { "default" };
    // Playback
    bool autoPreview = true, loop = false;
    // Library
    bool subfolders = true, presets = true, hiddenFiles = false;
    // Analysis
    bool analyseBpm = true, analyseKey = true, analyseTuning = true;
    int analyseSeconds = 120;

    classic::ThemeChoice themeChoice() const { return { theme, darkMode, colour }; }
    void setThemeChoice (const classic::ThemeChoice& c) { theme = c.theme; darkMode = c.darkMode; colour = c.colour; }

    // Calls f (name, member) for every setting, so load and save cannot drift apart.
    template <typename Self, typename F>
    static void forEach (Self& s, F&& f)
    {
        f ("confirmDelete", s.confirmDelete);   f ("rememberWindow", s.rememberWindow);
        f ("rememberFolder", s.rememberFolder); f ("showType", s.showType);
        f ("showLength", s.showLength);         f ("showBpm", s.showBpm);
        f ("showKey", s.showKey);               f ("showTuning", s.showTuning);
        f ("showFolder", s.showFolder);         f ("folderPath", s.folderPath);
        f ("estimateMarks", s.showEstimateMarks);
        f ("camelot", s.camelot);               f ("rowHeight", s.rowHeight);
        f ("theme", s.theme);                   f ("darkMode", s.darkMode);
        f ("colour", s.colour);
        f ("auto", s.autoPreview);
        f ("loop", s.loop);                     f ("subfolders", s.subfolders);
        f ("presets", s.presets);               f ("hiddenFiles", s.hiddenFiles);
        f ("analyseBpm", s.analyseBpm);         f ("analyseKey", s.analyseKey);
        f ("analyseTuning", s.analyseTuning);   f ("analyseSeconds", s.analyseSeconds);
    }

    void load (juce::PropertiesFile& file)
    {
        struct Reader
        {
            juce::PropertiesFile& f;
            void operator() (const char* n, bool& v) { v = f.getBoolValue (n, v); }
            void operator() (const char* n, int& v) { v = f.getIntValue (n, v); }
            void operator() (const char* n, juce::String& v) { v = f.getValue (n, v); }
        };
        forEach (*this, Reader { file });
        rowHeight = juce::jlimit (18, 28, rowHeight);
        analyseSeconds = juce::jlimit (30, 120, analyseSeconds);
    }

    void save (juce::PropertiesFile& file) const
    {
        forEach (*this, [&file] (const char* n, const auto& v) { file.setValue (n, v); });
    }
};
