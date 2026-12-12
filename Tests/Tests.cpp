#include <cstdio>
#include <cstring>
#include "../Source/Library.h"
#include "../Source/FileActions.h"

static int failures = 0;
static void check (bool ok, const char* what)
{
    std::printf ("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (! ok) ++failures;
}

int main()
{
    using namespace names;
    check (bpmFromName ("drum_loop_128bpm") == 128, "bpm: suffix");
    check (bpmFromName ("Break 92 BPM") == 92, "bpm: separate word");
    check (bpmFromName ("kick_01") == 0, "bpm: index numbers ignored");
    check (keyFromName ("pad_Am") == 21, "key: Am");
    check (keyFromName ("bass_F#min_120") == 18, "key: F#min");
    check (keyFromName ("chord Bbmaj") == 10, "key: Bbmaj");
    check (keyFromName ("Dog_bark") == -1, "key: ordinary words ignored");
    check (tuningFromName ("pad_432Hz") == 432 && tuningFromName ("sub 100hz") == 0, "tuning: from filename");

    check (bpmFromTag ("127.5") == 127.5 && bpmFromTag ("0") == 0 && bpmFromTag ("9000") == 0 && bpmFromTag ("abc") == 0,
           "tag bpm: plausible values only");
    check (keyFromTag ("Am") == 21 && keyFromTag ("A minor") == 21 && keyFromTag ("F# min") == 18, "tag key: minor");
    check (keyFromTag ("C") == 0 && keyFromTag ("Bb") == 10 && keyFromTag ("D major") == 2, "tag key: major");
    check (keyFromTag ("8A") == 21 && keyFromTag ("8B") == 0 && keyFromTag ("1A") == 20 && keyFromTag ("13A") == -1,
           "tag key: Camelot");
    check (keyFromTag ("") == -1 && keyFromTag ("Hello") == -1 && keyFromTag ("H") == -1, "tag key: junk ignored");
    for (int k = 0; k < 24; ++k) // the Camelot name the app shows must read back as the same key
    {
        const bool minor = k >= 12;
        const int root = minor ? (k + 3) % 12 : k % 12;
        check (keyFromTag (juce::String ((root * 7 + 7) % 12 + 1) + (minor ? "A" : "B")) == k, "tag key: Camelot round trip");
    }
    {
        juce::StringPairArray tags;
        tags.set ("acid tempo", "98");
        tags.set ("inKey", "Gm");
        double bpm = 0; int key = -1;
        readTags (tags, bpm, key);
        check (bpm == 98 && key == 19, "tags: ACID tempo and ASWG key");
    }

    {
        const auto base = juce::File::getSpecialLocation (juce::File::tempDirectory);
        const auto library = base.getChildFile ("Sample Library");
        const auto bass = library.getChildFile ("Cool Samples/Bass");
        check (folderPathFromRoot (bass.getChildFile ("a.wav"), { library }) == "Sample Library/Cool Samples/Bass",
               "folder path: from the added folder");
        check (folderPathFromRoot (library.getChildFile ("a.wav"), { library }) == "Sample Library",
               "folder path: file in the added folder itself");
        check (folderPathFromRoot (bass.getChildFile ("a.wav"), { bass, library }) == "Sample Library/Cool Samples/Bass",
               "folder path: outermost of nested folders");
        check (folderPathFromRoot (bass.getChildFile ("a.wav"), {}) == "Bass", "folder path: no added folder");
    }

    {
        // A WAV carrying a tempo and key in its tags, with plain names, read back through the library.
        auto folder = juce::File::createTempFile ("tags");
        folder.createDirectory();
        Library library;
        auto writeWav = [&] (const juce::String& name, const juce::StringPairArray& tags)
        {
            auto file = folder.getChildFile (name);
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> out (file.createOutputStream());
            std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (out.get(), 44100.0, 1, 16, tags, 0));
            if (writer != nullptr)
            {
                out.release();
                juce::AudioBuffer<float> silence (1, 4410);
                silence.clear();
                writer->writeFromAudioSampleBuffer (silence, 0, 4410);
            }
            return file;
        };
        juce::StringPairArray acid;
        acid.set (juce::WavAudioFormat::acidTempo, "98");
        acid.set (juce::WavAudioFormat::acidBeats, "4");
        acid.set (juce::WavAudioFormat::acidDenominator, "4");
        acid.set (juce::WavAudioFormat::acidNumerator, "4");
        const auto tagged = library.describe (writeWav ("plain.wav", acid));
        check (std::abs (tagged.bpm - 98) < 0.01, "library: tempo from WAV tags");
        const auto named = library.describe (writeWav ("loop_120bpm_Am.wav", {}));
        check (named.bpm == 120 && named.key == 21, "library: filename used without tags");
        check (library.describe (writeWav ("both_90bpm.wav", acid)).bpm == 98, "library: tag wins over filename");
        folder.deleteRecursively();
    }

    {
        const juce::String nasty ("a\tb\nc\r\\d\\\\ \\t end\\");
        check (cacheUnescape (cacheEscape (nasty)) == nasty, "cache: fields survive escaping");
        check (! cacheEscape (nasty).containsAnyOf ("\t\n\r"), "cache: no separators left in a field");
    }

    auto dir = juce::File::createTempFile ("presets");
    dir.createDirectory();
    auto vital = dir.getChildFile ("a.vital");
    vital.replaceWithText (R"({"preset_name":"Warm Pad","author":"me","preset_style":"Pad"})");
    check (presets::read (vital).name == "Warm Pad", "preset: Vital");

    char fxp[60] = {};
    std::memcpy (fxp, "CcnK", 4);
    std::memcpy (fxp + 16, "XfsX", 4);
    std::memcpy (fxp + 28, "Big Lead", 8);
    auto serum = dir.getChildFile ("b.fxp");
    serum.replaceWithData (fxp, sizeof (fxp));
    check (presets::read (serum).name == "Big Lead" && presets::read (serum).synth == "Serum", "preset: Serum fxp");

    auto serum2 = dir.getChildFile ("c.SerumPreset");
    serum2.replaceWithText (R"(XferJson..{"presetName":"Glass {Keys}","presetAuthor":"me"}..binary)");
    check (presets::read (serum2).name == "Glass {Keys}", "preset: SerumPreset (assumed layout)");

    auto broken = dir.getChildFile ("d.fxp");
    broken.replaceWithText ("junk");
    check (presets::read (broken).name == "d", "preset: damaged file falls back to filename");
    dir.deleteRecursively();

    {
        auto folder = juce::File::createTempFile ("rename");
        folder.createDirectory();
        auto a = folder.getChildFile ("a.wav"), b = folder.getChildFile ("b.wav");
        a.replaceWithText ("A");
        b.replaceWithText ("B");
        juce::File out;
        check (fileactions::rename (a, "b", out).isNotEmpty() && b.loadFileAsString() == "B" && a.existsAsFile(),
               "rename: never overwrites another file");
        check (fileactions::rename (a, "../x", out).isNotEmpty() && a.existsAsFile(), "rename: no path separators");
        check (fileactions::rename (a, "  ", out).isNotEmpty(), "rename: empty name refused");
        check (fileactions::rename (a, "c_v1.2", out).isEmpty() && out.getFileName() == "c_v1.2.wav"
                   && out.existsAsFile() && ! a.existsAsFile(), "rename: keeps extension");
        folder.deleteRecursively();
    }
   #if JUCE_LINUX
    {
        auto home = juce::File::createTempFile ("trash");
        home.createDirectory();
        setenv ("XDG_DATA_HOME", home.getFullPathName().toRawUTF8(), 1);
        auto victim = home.getChildFile ("my song #1.wav");
        for (auto* expected : { "my song #1.wav", "my song #1 2.wav" })
        {
            victim.replaceWithText ("x");
            check (fileactions::moveToTrash (victim) && ! victim.exists()
                       && home.getChildFile ("Trash/files").getChildFile (expected).existsAsFile(), "trash: file moved");
            const auto record = home.getChildFile ("Trash/info").getChildFile (juce::String (expected) + ".trashinfo");
            std::printf ("%s", record.loadFileAsString().toRawUTF8());
            check (record.loadFileAsString().contains ("my%20song%20%231.wav"), "trash: restore record written");
        }
        home.deleteRecursively();
    }
   #endif
    std::printf ("%d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
