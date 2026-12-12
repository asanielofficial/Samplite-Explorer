// Background folder scanner with an on-disk cache of what it read from each file.
#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <atomic>
#include <deque>
#include <map>
#include "Names.h"
#include "Presets.h"

struct Item
{
    juce::File file;
    juce::String name, type, details;
    double seconds = 0, bpm = 0, tuning = 0; // tuning: A4 in Hz
    int key = -1;
    bool isPreset = false;
};

// The file's folder, starting at the added folder that holds it: "Sample Library/Cool Samples/Bass".
// If added folders are nested, the outermost one is used.
inline juce::String folderPathFromRoot (const juce::File& file, const juce::Array<juce::File>& roots)
{
    const auto folder = file.getParentDirectory();
    juce::File root;
    for (auto& r : roots)
        if (file.isAChildOf (r) && (root == juce::File() || root.isAChildOf (r)))
            root = r;
    if (root == juce::File()) return folder.getFileName();

    auto path = root.getFileName();
    if (path.isEmpty()) path = root.getFullPathName(); // a whole drive
    path = path.trimCharactersAtEnd ("/\\");
    if (folder != root)
        path << "/" << folder.getRelativePathFrom (root).replaceCharacter (juce::File::getSeparatorChar(), '/');
    return path;
}

// Cache fields are separated by tabs and lines by newlines, so those are escaped inside a field.
inline juce::String cacheEscape (const juce::String& s)
{
    return s.replace ("\\", "\\\\").replace ("\t", "\\t").replace ("\n", "\\n").replace ("\r", "\\r");
}

inline juce::String cacheUnescape (const juce::String& s)
{
    if (! s.containsChar ('\\')) return s;
    juce::String out;
    for (auto p = s.getCharPointer(); ! p.isEmpty();)
    {
        auto c = *p++;
        if (c != '\\' || p.isEmpty()) { out += c; continue; }
        const auto e = *p++;
        juce::juce_wchar decoded = e; // a typed variable: a bare ternary of chars would append a number
        if (e == 't') decoded = '\t'; else if (e == 'n') decoded = '\n'; else if (e == 'r') decoded = '\r';
        out += decoded;
    }
    return out;
}

class Library : private juce::Thread
{
public:
    Library() : juce::Thread ("scanner") { formats.registerBasicFormats(); }
    ~Library() override
    {
        stopThread (10000);
        const juce::ScopedTryLock sl (cacheLock); // a scan thread that had to be killed may still hold it
        if (sl.isLocked()) saveCache();
    }

    juce::AudioFormatManager formats;

    struct Options
    {
        bool subfolders = true, presets = true, hiddenFiles = false;
    };

    void setOptions (const Options& o)
    {
        const juce::ScopedLock sl (lock);
        options = o;
    }

    static juce::File dataFolder()
    {
        auto dir = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                       .getChildFile ("SampliteExplorer");
        dir.createDirectory();
        return dir;
    }

    // The cache is a text file, one line per file with tab-separated fields, so that a library of
    // hundreds of thousands of files saves and loads in a fraction of a second.
    void loadCache()
    {
        dataFolder().getChildFile ("cache.xml").deleteFile(); // the slow format of earlier versions
        const auto text = cacheFile().loadFileAsString();
        auto p = text.getCharPointer();
        bool header = true;
        while (! p.isEmpty())
        {
            const auto lineStart = p;
            while (! p.isEmpty() && *p != '\n') ++p;
            const auto lineEnd = p;
            if (! p.isEmpty()) ++p;

            if (header)
            {
                if (juce::String (lineStart, lineEnd) != "SampliteCache\t" + juce::String (engineVersion))
                    return; // else read the files again
                header = false;
                continue;
            }
            juce::String f[10];
            int n = 0;
            for (auto q = lineStart, fieldStart = lineStart;; ++q)
                if (q == lineEnd || *q == '\t')
                {
                    if (n < 10) f[n] = juce::String (fieldStart, q);
                    ++n;
                    if (q == lineEnd) break;
                    fieldStart = q + 1;
                }
            if (n != 10) continue;

            Item it;
            it.file = juce::File (cacheUnescape (f[0]));
            it.name = cacheUnescape (f[2]);
            it.type = cacheUnescape (f[3]);
            it.seconds = f[4].getDoubleValue();
            it.bpm = f[5].getDoubleValue();
            it.key = f[6].getIntValue();
            it.tuning = f[7].getDoubleValue();
            it.isPreset = f[8] == "1";
            it.details = cacheUnescape (f[9]);
            cache[it.file.getFullPathName()] = { cacheUnescape (f[1]), it };
        }
    }

    // Replaces any scan in progress. Results are collected with drain().
    void scan (const juce::Array<juce::File>& folders)
    {
        stopThread (30000);
        {
            const juce::ScopedLock sl (lock);
            pending.clear();
            jobs.clear();
            for (auto& f : folders) jobs.push_back ({ f, false });
            busy = true;
        }
        startThread();
    }

    // Queues one folder behind anything already running. force ignores the cache.
    void rescanFolder (const juce::File& folder, bool force)
    {
        {
            const juce::ScopedLock sl (lock);
            jobs.push_back ({ folder, force });
            if (busy) return; // the running thread will pick it up
            busy = true;
        }
        stopThread (30000); // let a finishing thread exit
        startThread();
    }

    void clearCache()
    {
        stopThread (30000);
        busy = false;
        const juce::ScopedLock sl (cacheLock);
        cache.clear();
        cacheFile().deleteFile();
    }

    // Takes up to max results, so one timer tick never has too much to add to the list.
    std::vector<Item> drain (size_t max = 8000)
    {
        const juce::ScopedLock sl (lock);
        std::vector<Item> out;
        if (pending.size() <= max) { out.swap (pending); return out; }
        out.assign (std::make_move_iterator (pending.begin()), std::make_move_iterator (pending.begin() + (std::ptrdiff_t) max));
        pending.erase (pending.begin(), pending.begin() + (std::ptrdiff_t) max);
        return out;
    }

    bool isScanning() const { return busy; }

    bool hasPending() const
    {
        const juce::ScopedLock sl (lock);
        return ! pending.empty();
    }

    // Reads one file now, bypassing the cache. Safe to call while a scan runs.
    Item describe (const juce::File& file)
    {
        return presets::isPresetFile (file) ? readPreset (file) : readSample (file);
    }

private:
    static constexpr int engineVersion = 4; // bump when what is read from files changes
    struct Cached { juce::String stamp; Item item; };
    struct Job { juce::File folder; bool force; };

    Options currentOptions() const
    {
        const juce::ScopedLock sl (lock);
        return options;
    }

    static juce::File cacheFile() { return dataFolder().getChildFile ("cache.tsv"); }

    // Writes to a temporary file first, so an interrupted save never damages the cache.
    void saveCache()
    {
        juce::TemporaryFile temp (cacheFile());
        {
            juce::FileOutputStream out (temp.getFile());
            if (out.failedToOpen()) return;
            out.setPosition (0);
            out.truncate();
            out << "SampliteCache\t" << engineVersion << "\n";
            for (auto& [path, c] : cache)
            {
                const auto& it = c.item;
                out << cacheEscape (path) << '\t' << cacheEscape (c.stamp) << '\t' << cacheEscape (it.name) << '\t' << cacheEscape (it.type) << '\t'
                    << juce::String (it.seconds, 6) << '\t' << juce::String (it.bpm, 3) << '\t' << it.key << '\t'
                    << juce::String (it.tuning, 3) << '\t' << (it.isPreset ? "1" : "0") << '\t' << cacheEscape (it.details) << '\n';
            }
            out.flush();
            if (out.getStatus().failed()) return;
        }
        temp.overwriteTargetFileWithTemporary();
        dirty = false;
        lastSave = juce::Time::getMillisecondCounter();
    }

    void run() override
    {
        for (;;)
        {
            Job job;
            bool idle = false;
            {
                const juce::ScopedLock sl (lock);
                if (threadShouldExit()) return;
                idle = jobs.empty();
                if (! idle) { job = jobs.front(); jobs.pop_front(); }
            }
            if (idle)
            {
                {
                    const juce::ScopedLock sl (cacheLock);
                    if (dirty) saveCache(); // so a crash or a killed app later loses nothing
                }
                const juce::ScopedLock sl (lock);
                if (! jobs.empty()) continue; // queued while saving
                busy = false;
                return;
            }
            scanFolder (job, currentOptions());
        }
    }

    void scanFolder (const Job& job, const Options& o)
    {
        const int what = juce::File::findFiles | (o.hiddenFiles ? 0 : juce::File::ignoreHiddenFiles);
        for (const auto& entry : juce::RangedDirectoryIterator (job.folder, o.subfolders, "*", what))
        {
            if (threadShouldExit()) return;
            const auto file = entry.getFile();
            const bool preset = presets::isPresetFile (file);
            if ((! o.hiddenFiles && file.getFileName().startsWithChar ('.'))
                 || (preset && ! o.presets)
                 || (! preset && formats.findFormatForFileExtension (file.getFileExtension()) == nullptr))
                continue;

            const auto path = file.getFullPathName();
            const auto stamp = juce::String (entry.getFileSize()) + ":"
                             + juce::String (entry.getModificationTime().toMilliseconds());
            Item item;
            bool known = false;
            if (! job.force)
            {
                const juce::ScopedLock sl (cacheLock);
                auto found = cache.find (path);
                if (found != cache.end() && found->second.stamp == stamp) { item = found->second.item; known = true; }
            }
            if (! known)
            {
                item = preset ? readPreset (file) : readSample (file);
                const juce::ScopedLock sl (cacheLock);
                cache.insert_or_assign (path, Cached { stamp, item });
                dirty = true;
                // Save as we go: a very large first scan must not be lost if the app is closed or crashes.
                if (juce::Time::getMillisecondCounter() - lastSave > 30000) saveCache();
            }

            for (;;) // don't run far ahead of the list
            {
                {
                    const juce::ScopedLock sl (lock);
                    if (pending.size() < 20000) { pending.push_back (std::move (item)); break; }
                }
                if (threadShouldExit()) return;
                wait (20);
            }
        }
    }

    static Item readPreset (const juce::File& file)
    {
        const auto info = presets::read (file);
        Item it;
        it.file = file;
        it.isPreset = true;
        it.name = info.name;
        it.type = info.synth;
        it.details = info.details;
        return it;
    }

    Item readSample (const juce::File& file)
    {
        Item it;
        it.file = file;
        it.name = file.getFileName();
        it.type = file.getFileExtension().substring (1).toUpperCase();
        const auto stem = file.getFileNameWithoutExtension();
        it.tuning = names::tuningFromName (stem);

        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
        if (reader == nullptr || reader->sampleRate <= 0) { it.details = "Unreadable file\n"; }
        else
        {
            it.seconds = (double) reader->lengthInSamples / reader->sampleRate;
            it.details << "Sample rate: " << juce::String (reader->sampleRate, 0) << " Hz\n"
                       << "Channels: " << (int) reader->numChannels << "\n"
                       << "Bit depth: " << (int) reader->bitsPerSample << "\n";
            names::readTags (reader->metadataValues, it.bpm, it.key); // tags first, then the filename
        }
        if (it.bpm <= 0) it.bpm = names::bpmFromName (stem);
        if (it.key < 0) it.key = names::keyFromName (stem);
        return it;
    }

    std::deque<Job> jobs;
    Options options;
    std::atomic<bool> busy { false };
    std::map<juce::String, Cached> cache; // only touched by the scanner while it runs
    std::vector<Item> pending;
    juce::CriticalSection lock, cacheLock;
    bool dirty = false;
    juce::uint32 lastSave = juce::Time::getMillisecondCounter();
};
