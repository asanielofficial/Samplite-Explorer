// BPM, key and tuning read from file tags and filenames. Nothing here looks at the audio.
#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

namespace names
{
inline const juce::StringArray& keyNames()
{
    static const juce::StringArray names = []
    {
        juce::StringArray n;
        for (auto* mode : { "maj", "min" })
            for (auto* note : { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" })
                n.add (juce::String (note) + " " + mode);
        return n;
    }();
    return names;
}

inline juce::StringArray tokens (const juce::String& fileName)
{
    return juce::StringArray::fromTokens (fileName, " _-.()[]", "");
}

// "loop_128bpm", "128 BPM loop", or a lone number from 60 to 200.
inline double bpmFromName (const juce::String& name)
{
    auto t = tokens (name);
    for (int i = 0; i < t.size(); ++i)
    {
        auto s = t[i].toLowerCase();
        if (s.endsWith ("bpm"))
        {
            auto num = s.dropLastCharacters (3);
            if (num.isEmpty() && i > 0) num = t[i - 1];
            if (num.isNotEmpty() && num.containsOnly ("0123456789")) return num.getDoubleValue();
        }
    }
    for (auto& s : t)
        if (s.containsOnly ("0123456789") && s.length() >= 2)
        {
            auto v = s.getIntValue();
            if (v >= 60 && v <= 200 && s[0] != '0') return v;
        }
    return 0;
}

// Accepts Am, A#min, Bbmaj, F#minor. A bare letter is too ambiguous to count.
inline int keyFromName (const juce::String& name)
{
    auto t = tokens (name);
    for (int i = t.size(); --i >= 0;)
    {
        auto s = t[i];
        auto first = juce::CharacterFunctions::toUpperCase (s[0]);
        if (first < 'A' || first > 'G') continue;
        const int bases[] = { 9, 11, 0, 2, 4, 5, 7 };
        int note = bases[first - 'A'], pos = 1;
        if (s[pos] == '#') { ++note; ++pos; }
        else if (s[pos] == 'b') { --note; ++pos; }
        auto mode = s.substring (pos);
        auto lower = mode.toLowerCase();
        const bool minor = mode == "m" || lower == "min" || lower == "minor";
        const bool major = lower == "maj" || lower == "major";
        if (minor || major) return (note + 12) % 12 + (minor ? 12 : 0);
    }
    return -1;
}

// A tempo from a tag value, such as "128" or "127.5". 0 if it is not a plausible tempo.
inline double bpmFromTag (const juce::String& value)
{
    const double v = value.trim().getDoubleValue();
    return v >= 40.0 && v <= 300.0 ? v : 0.0;
}

// A key from a tag value: "Am", "F# minor", "Bb", "C major" or Camelot ("8A"). A bare note is major.
inline int keyFromTag (const juce::String& value)
{
    const auto s = value.removeCharacters (" \t").trim();
    if (s.isEmpty()) return -1;

    const auto digits = s.initialSectionContainingOnly ("0123456789");
    if (digits.isNotEmpty() && digits.length() == s.length() - 1 && s.length() >= 2)
    {
        const int number = digits.getIntValue();
        const auto letter = juce::CharacterFunctions::toUpperCase (s.getLastCharacter());
        if (number < 1 || number > 12 || (letter != 'A' && letter != 'B')) return -1;
        const int major = (((number - 8) * 7) % 12 + 12) % 12; // inverse of the Camelot numbering
        return letter == 'B' ? major : (major + 9) % 12 + 12;
    }

    const auto first = juce::CharacterFunctions::toUpperCase (s[0]);
    if (first < 'A' || first > 'G') return -1;
    const bool bare = s.length() == 1 || (s.length() == 2 && (s[1] == '#' || s[1] == 'b'));
    if (bare) return keyFromName (s + "maj");
    return keyFromName (s);
}

// Looks through a file's tags (WAV: ACID and iXML/ASWG; Ogg: none of these) for a tempo and a key.
inline void readTags (const juce::StringPairArray& tags, double& bpm, int& key)
{
    for (const auto& name : tags.getAllKeys())
    {
        const auto id = name.toLowerCase().removeCharacters (" _-");
        const auto& value = tags[name];
        if (bpm <= 0 && (id == "bpm" || id == "tempo" || id == "acidtempo")) bpm = bpmFromTag (value);
        if (key < 0 && (id == "key" || id == "inkey" || id == "initialkey")) key = keyFromTag (value);
    }
}

// "pad_432Hz" or "pad 432 Hz". Only plausible A4 values, so "100hz" sub tones don't count.
inline double tuningFromName (const juce::String& name)
{
    auto t = tokens (name);
    for (int i = 0; i < t.size(); ++i)
    {
        auto s = t[i].toLowerCase();
        if (! s.endsWith ("hz")) continue;
        auto num = s.dropLastCharacters (2);
        if (num.isEmpty() && i > 0) num = t[i - 1];
        const double v = num.getDoubleValue();
        if (num.containsOnly ("0123456789") && v >= 400 && v <= 480) return v;
    }
    return 0;
}
} // namespace names
