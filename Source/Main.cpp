#include <juce_audio_utils/juce_audio_utils.h>
#include <classic_look/classic_look.h>
#include <algorithm>
#include <set>
#include "FolderTree.h"
#include "FileTable.h"
#include "FileActions.h"
#include "Library.h"
#include "Prefs.h"
#include "PreferencesDialog.h"
#include "VolumeControl.h"

using classic::bevel;

// Waveform for samples, metadata text for presets. Click or drag to seek.
class Preview : public juce::Component, private juce::ChangeListener
{
public:
    Preview (juce::AudioFormatManager& formats, juce::AudioTransportSource& t)
        : transport (t), thumbnail (256, formats, cache)
    {
        thumbnail.addChangeListener (this);
    }

    ~Preview() override { thumbnail.removeChangeListener (this); }

    void show (const Item* item)
    {
        thumbnail.clear();
        text.clear();
        audio = item != nullptr && ! item->isPreset;
        if (audio) thumbnail.setSource (new juce::FileInputSource (item->file));
        else if (item != nullptr)
            text << item->name << "\n" << item->type << " preset (no audio preview)\n" << item->details;
        else text = "Select a sound to preview it.";
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds();
        g.fillAll (classic::pal().window);
        const auto inner = r.reduced (4);
        g.setFont (classic::font());
        if (audio && thumbnail.getTotalLength() > 0)
        {
            const double length = thumbnail.getTotalLength();
            g.setColour (classic::pal().wave);
            thumbnail.drawChannels (g, inner, 0.0, length, 0.95f);
            g.setColour (juce::Colours::red);
            const double pos = transport.getCurrentPosition() / length;
            g.fillRect (inner.getX() + juce::roundToInt (juce::jlimit (0.0, 1.0, pos) * inner.getWidth()),
                        inner.getY(), 1, inner.getHeight());
        }
        else
        {
            g.setColour (classic::pal().text);
            g.drawFittedText (text, inner.reduced (4), juce::Justification::topLeft, 8, 1.0f);
        }
        bevel (g, r, true);
    }

    void mouseDown (const juce::MouseEvent& e) override { seek (e); }
    void mouseDrag (const juce::MouseEvent& e) override { seek (e); }

private:
    void seek (const juce::MouseEvent& e)
    {
        if (! audio) return;
        const double p = juce::jlimit (0.0, 1.0, (e.x - 4) / (double) juce::jmax (1, getWidth() - 8));
        transport.setPosition (p * thumbnail.getTotalLength());
        repaint();
    }

    void changeListenerCallback (juce::ChangeBroadcaster*) override { repaint(); }

    juce::AudioTransportSource& transport;
    juce::AudioThumbnailCache cache { 32 };
    juce::AudioThumbnail thumbnail;
    juce::String text { "Select a sound to preview it." };
    bool audio = false;
};

class MainComponent : public juce::Component,
                      public juce::DragAndDropContainer,
                      public juce::FileDragAndDropTarget,
                      private juce::MenuBarModel,
                      private juce::TableListBoxModel,
                      private juce::Timer
{
    enum Column { nameCol = 1, typeCol, lengthCol, bpmCol, keyCol, tuningCol, folderCol };
    enum Command { addCmd = 1, removeCmd, rescanCmd, quitCmd, autoCmd, loopCmd, aboutCmd, prefsCmd, darkCmd,
                   themeCmd = 100, colourCmd = 200 };

public:
    MainComponent (const juce::StringArray& args, classic::Look& lookToUse) : look (lookToUse)
    {
        juce::PropertiesFile::Options options;
        options.applicationName = "settings";
        settings = std::make_unique<juce::PropertiesFile> (Library::dataFolder().getChildFile ("settings.xml"), options);

        prefs.load (*settings);
        look.applyTheme (prefs.theme, prefs.darkMode, prefs.colour);
        const auto audioState = juce::XmlDocument::parse (settings->getValue ("audio"));
        deviceManager.initialise (0, 2, audioState.get(), true);
        deviceManager.addAudioCallback (&player);
        player.setSource (&transport);
        readAhead.startThread();

        for (auto* c : std::initializer_list<juce::Component*> { &menu, &addButton, &search, &typeBox, &keyBox,
                 &bpmMin, &bpmMax, &folderTree, &table, &preview, &playButton, &stopButton, &autoPlay,
                 &loop, &volume, &searchLabel, &bpmLabel, &toLabel, &status, &folderButton })
            addAndMakeVisible (c);
        folderButton.onClick = [this] { showFolderMenu (folderState.selected, &folderButton); };

        menu.setModel (this);
        addButton.onClick = [this] { chooseFolder(); };
        playButton.onClick = [this] { play(); };
        stopButton.onClick = [this] { transport.stop(); transport.setPosition (0); preview.repaint(); };

        for (auto* e : { &search, &bpmMin, &bpmMax })
        {
            e->setFont (classic::font());
            e->onTextChange = [this] { applyFilter(); };
        }
        bpmMin.setInputRestrictions (3, "0123456789");
        bpmMax.setInputRestrictions (3, "0123456789");

        typeBox.addItemList ({ "All files", "Samples", "Presets", "Serum", "Vital", "Other VST" }, 1);
        keyBox.addItem ("Any key", 1);
        for (auto* b : { &typeBox, &keyBox })
        {
            b->setSelectedId (1, juce::dontSendNotification);
            b->onChange = [this] { applyFilter(); };
        }

        autoPlay.setToggleState (prefs.autoPreview, juce::dontSendNotification);
        loop.setToggleState (prefs.loop, juce::dontSendNotification);
        autoPlay.onClick = [this] { prefs.autoPreview = autoPlay.getToggleState(); };
        loop.onClick = [this]
        {
            prefs.loop = loop.getToggleState();
            if (source != nullptr) source->setLooping (prefs.loop);
        };
        volume.onGainChange = [this] (float gain) { transport.setGain (gain); };
        // "volume" is the linear level saved by earlier versions.
        const auto oldLevel = (float) settings->getDoubleValue ("volume", 0.8);
        volume.restore (settings->getDoubleValue ("volumeDb", juce::Decibels::gainToDecibels (oldLevel, -60.0f)),
                        settings->getBoolValue ("muted"));

        auto& header = table.getHeader();
        const std::pair<const char*, int> columns[] = { { "Name", 220 }, { "Type", 80 }, { "Length", 65 },
                                                        { "BPM", 55 }, { "Key", 70 }, { "Tuning", 75 }, { "Folder", 110 } };
        int id = 1;
        for (auto& [title, width] : columns) header.addColumn (title, id++, width, 40);
        header.setSortColumnId (nameCol, true);
        table.setModel (this);
        table.onCursorMoved = [this] (int row) { previewRow (row); };
        table.onRename = [this] { renameSelected(); };
        table.setHeaderHeight (20);
        table.setOutlineThickness (2);
        table.getViewport()->getVerticalScrollBar().setAutoHide (false);
        folderState.onSelect = [this] { applyFilter(); };
        folderState.onMenu = [this] (juce::File f) { showFolderMenu (f, nullptr); };
        folderTree.setDefaultOpenness (false);
        folderTree.setRootItem (&allFolders);
        allFolders.setOpen (true);
        for (auto* l : { &searchLabel, &bpmLabel, &toLabel, &status }) l->setFont (classic::font());
        // Keep Space for play/stop rather than clicking whichever button was used last.
        for (auto* b : std::initializer_list<juce::Component*> { &addButton, &playButton, &stopButton, &autoPlay, &loop,
                                                                    &folderButton })
            b->setWantsKeyboardFocus (false);

        library.loadCache();
        juce::StringArray saved;
        saved.addLines (settings->getValue ("folders"));
        saved.addArray (args);
        for (auto& path : saved)
            if (juce::File::isAbsolutePath (path) && juce::File (path).isDirectory())
                roots.addIfNotAlreadyThere (juce::File (path));
        if (prefs.rememberFolder)
        {
            const auto last = settings->getValue ("selected");
            if (juce::File::isAbsolutePath (last) && juce::File (last).isDirectory())
                folderState.selected = juce::File (last);
        }
        applyView();
        library.setOptions (libraryOptions());
        rescan();

        setSize (900, 600);
        startTimerHz (30);
    }

    ~MainComponent() override
    {
        prefsWindow.reset();
        readColumnVisibility();
        prefs.save (*settings);
        settings->setValue ("selected", folderState.selected.getFullPathName());
        if (auto state = deviceManager.createStateXml())
            settings->setValue ("audio", state.get());
        settings->setValue ("volumeDb", volume.getDecibels());
        settings->setValue ("muted", volume.isMuted());
        settings->saveIfNeeded();
        menu.setModel (nullptr);
        folderTree.setRootItem (nullptr);
        transport.setSource (nullptr);
        player.setSource (nullptr);
        deviceManager.removeAudioCallback (&player);
    }

    juce::String savedWindowState() const
    {
        return prefs.rememberWindow ? settings->getValue ("window") : juce::String();
    }

    void storeWindowState (const juce::String& state) { settings->setValue ("window", state); }

    void lookAndFeelChanged() override
    {
        for (auto* e : { &search, &bpmMin, &bpmMax })
        {
            e->setColour (juce::TextEditor::textColourId, classic::pal().text);
            e->applyColourToAllText (classic::pal().text);
        }
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (classic::pal().face);
        for (int y : { 20, 54 }) // etched separators
        {
            g.setColour (classic::pal().shadow); g.fillRect (0, y, getWidth(), 1);
            g.setColour (classic::pal().edge);  g.fillRect (0, y + 1, getWidth(), 1);
        }
        bevel (g, status.getBounds().expanded (2, 1), true);
    }

    void paintOverChildren (juce::Graphics& g) override
    {
        bevel (g, table.getBounds(), true);
        bevel (g, folderTree.getBounds().expanded (2), true);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        menu.setBounds (r.removeFromTop (20));
        auto bar = r.removeFromTop (36).reduced (6, 7);
        addButton.setBounds (bar.removeFromLeft (90));
        bar.removeFromLeft (10);
        keyBox.setBounds (bar.removeFromRight (90));
        bar.removeFromRight (8);
        bpmMax.setBounds (bar.removeFromRight (42));
        toLabel.setBounds (bar.removeFromRight (22));
        bpmMin.setBounds (bar.removeFromRight (42));
        bpmLabel.setBounds (bar.removeFromRight (38));
        bar.removeFromRight (8);
        typeBox.setBounds (bar.removeFromRight (105));
        bar.removeFromRight (8);
        searchLabel.setBounds (bar.removeFromLeft (50));
        search.setBounds (bar);

        status.setBounds (r.removeFromBottom (22).reduced (4, 2));
        r.reduce (6, 4);
        auto transportRow = r.removeFromBottom (30).withTrimmedTop (5);
        playButton.setBounds (transportRow.removeFromLeft (75));
        transportRow.removeFromLeft (4);
        stopButton.setBounds (transportRow.removeFromLeft (75));
        transportRow.removeFromLeft (12);
        autoPlay.setBounds (transportRow.removeFromLeft (110));
        loop.setBounds (transportRow.removeFromLeft (70));
        volume.setBounds (transportRow.removeFromRight (juce::jmin (350, transportRow.getWidth() - 8)));
        preview.setBounds (r.removeFromBottom (130).withTrimmedTop (5));
        auto sidebar = r.removeFromLeft (190);
        folderButton.setBounds (sidebar.removeFromTop (22));
        folderTree.setBounds (sidebar.withTrimmedTop (3).reduced (2));
        r.removeFromLeft (5);
        table.setBounds (r);
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress (',', juce::ModifierKeys::commandModifier, 0)) { openPreferences(); return true; }
        if (key != juce::KeyPress::spaceKey) return false;
        if (transport.isPlaying()) transport.stop();
        else play();
        return true;
    }

    // Dropping folders onto the window adds them to the library.
    bool isInterestedInFileDrag (const juce::StringArray& files) override
    {
        return std::any_of (files.begin(), files.end(), [] (auto& f) { return juce::File (f).isDirectory(); });
    }

    void filesDropped (const juce::StringArray& files, int, int) override
    {
        for (auto& f : files)
            if (juce::File (f).isDirectory()) roots.addIfNotAlreadyThere (juce::File (f));
        foldersChanged();
    }

private:
    // Drag out: hand the real files to the OS once the drag leaves the window.
    juce::var getDragSourceDescription (const juce::SparseSet<int>& rows) override
    {
        dragFiles.clear();
        for (int i = 0; i < rows.size(); ++i)
            if (juce::isPositiveAndBelow (rows[i], (int) visible.size()))
                dragFiles.add (items[visible[(size_t) rows[i]]].file.getFullPathName());
        return dragFiles.isEmpty() ? juce::var() : juce::var ("files");
    }

    bool shouldDropFilesWhenDraggedExternally (const juce::DragAndDropTarget::SourceDetails&,
                                               juce::StringArray& files, bool& canMoveFiles) override
    {
        files = dragFiles;
        canMoveFiles = false; // never let the target move the originals
        return ! files.isEmpty();
    }

    int getNumRows() override { return (int) visible.size(); }

    void paintRowBackground (juce::Graphics& g, int, int, int, bool selected) override
    {
        g.fillAll (selected ? classic::pal().selection : classic::pal().window);
    }

    void paintCell (juce::Graphics& g, int row, int column, int w, int h, bool selected) override
    {
        if (! juce::isPositiveAndBelow (row, (int) visible.size())) return;
        g.setColour (selected ? classic::pal().selectionText : classic::pal().text);
        g.setFont (classic::font());
        g.drawText (cellText (items[visible[(size_t) row]], column), 6, 0, w - 8, h,
                    juce::Justification::centredLeft);
    }

    juce::String keyName (int key) const
    {
        if (! prefs.camelot) return names::keyNames()[key];
        const bool minor = key >= 12;
        const int root = minor ? (key + 3) % 12 : key % 12; // minor keys share the relative major's number
        return juce::String ((root * 7 + 7) % 12 + 1) + (minor ? "A" : "B");
    }

    juce::String cellText (const Item& it, int column) const
    {
        switch (column)
        {
            case nameCol:   return it.name;
            case typeCol:   return it.type;
            case lengthCol: return it.isPreset || it.seconds <= 0 ? juce::String()
                                 : juce::String (it.seconds, 2) + " s";
            case bpmCol:    return it.bpm > 0 ? juce::String (juce::roundToInt (it.bpm))
                                              : juce::String();
            case keyCol:    return it.key >= 0 ? keyName (it.key)
                                               : juce::String();
            case tuningCol: return it.tuning > 0 ? juce::String (juce::roundToInt (it.tuning)) + " Hz"
                                                  : juce::String();
            case folderCol: return prefs.folderPath ? folderPathFromRoot (it.file, roots)
                                                    : it.file.getParentDirectory().getFileName();
            default:        return {};
        }
    }

    // A long folder path may not fit its column.
    juce::String getCellTooltip (int row, int column) override
    {
        if (column != folderCol || ! prefs.folderPath || ! juce::isPositiveAndBelow (row, (int) visible.size())) return {};
        return cellText (items[visible[(size_t) row]], column);
    }

    // Presets have no audio to play, so double-clicking one opens it.
    void cellDoubleClicked (int row, int, const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() || e.mods.isShiftDown() || e.mods.isCommandDown()
             || ! juce::isPositiveAndBelow (row, (int) visible.size())) return;
        const auto& item = items[visible[(size_t) row]];
        if (item.isPreset && ! item.file.startAsProcess())
            warn ("Open", "No application could open:\n" + item.file.getFileName());
    }

    void sortOrderChanged (int, bool) override { applyFilter(); }
    void selectedRowsChanged (int row) override
    {
        if (refreshing || juce::ModifierKeys::currentModifiers.isPopupMenu()) return;
        if (table.isRowSelected (row)) previewRow (row); // not when Ctrl just deselected it
    }

    void previewRow (int row)
    {
        if (! juce::isPositiveAndBelow (row, (int) visible.size())) return;
        load (items[visible[(size_t) row]]);
        if (autoPlay.getToggleState()) play();
    }

    void cellClicked (int row, int, const juce::MouseEvent& e) override
    {
        table.rowClicked (row, e.mods);
        if (e.mods.isPopupMenu()) { showFileMenu(); return; }
        if (e.mods.isShiftDown() || e.mods.isCommandDown()) return;
        // Clicking the already selected sample plays it again.
        if (juce::isPositiveAndBelow (row, (int) visible.size())
             && items[visible[(size_t) row]].file == loaded && autoPlay.getToggleState())
            play();
    }

    void returnKeyPressed (int) override { openSelected(); }
    void deleteKeyPressed (int) override { confirmDelete(); }

    juce::Array<juce::File> selectedFiles() const
    {
        juce::Array<juce::File> files;
        const auto rows = table.getSelectedRows();
        for (int i = 0; i < rows.size(); ++i)
            if (juce::isPositiveAndBelow (rows[i], (int) visible.size()))
                files.add (items[visible[(size_t) rows[i]]].file);
        return files;
    }

    void showFileMenu()
    {
        const int count = selectedFiles().size();
        if (count == 0) return;
        juce::PopupMenu m;
        m.addItem (1, "Open", count <= 15);
        m.addItem (2, "Open Containing Folder");
        m.addSeparator();
        m.addItem (3, "Rename...", count == 1);
        m.addItem (4, count == 1 ? juce::String ("Delete...") : "Delete " + juce::String (count) + " Files...");
        m.showMenuAsync (juce::PopupMenu::Options(),
                         [safe = juce::Component::SafePointer<MainComponent> (this)] (int choice)
                         {
                             if (safe == nullptr) return;
                             if (choice == 1) safe->openSelected();
                             else if (choice == 2) safe->revealSelected();
                             else if (choice == 3) safe->renameSelected();
                             else if (choice == 4) safe->confirmDelete();
                         });
    }

    // Opens each file in whatever application the system associates with it.
    void openSelected()
    {
        const auto files = selectedFiles();
        if (files.size() > 15) return;
        juce::StringArray failed;
        for (auto& f : files)
            if (! f.startAsProcess()) failed.add (f.getFileName());
        if (! failed.isEmpty())
            warn ("Open", "No application could open:\n" + failed.joinIntoString ("\n"));
    }

    void revealSelected()
    {
        juce::StringArray done; // one window per folder, at most five
        for (auto& f : selectedFiles())
            if (done.size() < 5 && done.addIfNotAlreadyThere (f.getParentDirectory().getFullPathName()))
                f.revealToUser();
    }

    void warn (const juce::String& title, const juce::String& message)
    {
        juce::AlertWindow::showAsync (juce::MessageBoxOptions().withTitle (title).withMessage (message)
                                          .withButton ("OK").withAssociatedComponent (this), nullptr);
    }

    // Closes the previewed file so the system will let us rename or delete it.
    void releasePreview()
    {
        transport.stop();
        transport.setSource (nullptr);
        source.reset();
        loaded = juce::File();
        preview.show (nullptr);
    }

    void forget (const juce::File& file)
    {
        {
            const juce::ScopedValueSetter<bool> guard (refreshing, true);
            table.deselectAllRows(); // row numbers are about to change
            visible.clear();
        }
        seen.erase (file.getFullPathName());
        items.erase (std::remove_if (items.begin(), items.end(),
                                     [&file] (const Item& it) { return it.file.getFullPathName() == file.getFullPathName(); }),
                     items.end());
    }

    void renameSelected()
    {
        const auto files = selectedFiles();
        if (files.size() != 1) return;
        const auto file = files[0];
        juce::String message = "New name for " + file.getFileName()
                                 + "  (" + file.getFileExtension() + " is kept)";
        if (presets::isPresetFile (file))
            message << "\nThe preset name stored inside the file is not changed.";

        dialog = std::make_unique<juce::AlertWindow> ("Rename", message, juce::MessageBoxIconType::NoIcon, this);
        dialog->addTextEditor ("name", file.getFileNameWithoutExtension());
        dialog->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
        dialog->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        dialog->enterModalState (true, juce::ModalCallbackFunction::create (
            [safe = juce::Component::SafePointer<MainComponent> (this), file] (int result)
            {
                if (safe == nullptr) return;
                const auto name = safe->dialog->getTextEditorContents ("name");
                safe->dialog->setVisible (false);
                if (result == 1) safe->applyRename (file, name);
            }), false);
        if (auto* editor = dialog->getTextEditor ("name"))
        {
            editor->grabKeyboardFocus();
            editor->selectAll();
        }
    }

    void applyRename (const juce::File& file, const juce::String& name)
    {
        releasePreview();
        juce::File renamed;
        const auto error = fileactions::rename (file, name, renamed);
        if (error.isNotEmpty()) { warn ("Rename", error); return; }
        if (renamed.getFileName() == file.getFileName()) return;
        forget (file);
        seen.insert (renamed.getFullPathName());
        items.push_back (library.describe (renamed)); // reads BPM, key and tuning hints in the new name
        applyFilter ({ renamed });
    }

    void confirmDelete()
    {
        const auto files = selectedFiles();
        if (files.isEmpty()) return;
        if (! prefs.confirmDelete) { deleteFiles (files); return; }
       #if JUCE_WINDOWS
        const juce::String bin = "Recycle Bin";
       #else
        const juce::String bin = "Trash";
       #endif
        juce::String message = files.size() == 1 ? "Move " + files[0].getFileName() + " to the " + bin + "?"
                                                 : "Move these " + juce::String (files.size()) + " files to the " + bin + "?\n";
        if (files.size() > 1)
        {
            for (int i = 0; i < juce::jmin (8, files.size()); ++i) message << "\n" << files[i].getFileName();
            if (files.size() > 8) message << "\n...and " << files.size() - 8 << " more";
        }
        juce::AlertWindow::showAsync (juce::MessageBoxOptions().withTitle ("Delete").withMessage (message)
                                          .withButton ("Delete").withButton ("Cancel").withAssociatedComponent (this),
                                      [safe = juce::Component::SafePointer<MainComponent> (this), files] (int result)
                                      {
                                          if (safe != nullptr && result == 1) safe->deleteFiles (files);
                                      });
    }

    void deleteFiles (const juce::Array<juce::File>& files)
    {
        releasePreview();
        juce::StringArray failed;
        for (auto& f : files)
        {
            if (fileactions::moveToTrash (f)) forget (f);
            else failed.add (f.getFileName());
        }
        applyFilter();
        if (! failed.isEmpty())
            warn ("Delete", "These files were not deleted:\n" + failed.joinIntoString ("\n", 0, 10));
    }

    juce::String formatSummary()
    {
        juce::String text = "Audio files (preview; BPM and key from tags or filename):\n";
        for (int i = 0; i < library.formats.getNumKnownFormats(); ++i)
        {
            auto* format = library.formats.getKnownFormat (i);
            auto extensions = format->getFileExtensions();
            extensions.removeDuplicates (true);
            text << "  " << format->getFormatName().replace (" file", "") << ":  "
                 << extensions.joinIntoString (" ") << "\n";
        }
        return text + "\nSynth presets (details only, no audio):\n"
                      "  Serum:  .fxp  .SerumPreset\n"
                      "  Vital:  .vital\n"
                      "  VST2:  .fxp  .fxb\n"
                      "  VST3:  .vstpreset";
    }

    void load (const Item& it)
    {
        if (it.file == loaded) return;
        transport.stop();
        transport.setSource (nullptr);
        source.reset();
        loaded = it.file;
        preview.show (&it);
        if (it.isPreset) return;
        if (auto* reader = library.formats.createReaderFor (it.file))
        {
            const double rate = reader->sampleRate;
            source = std::make_unique<juce::AudioFormatReaderSource> (reader, true);
            source->setLooping (loop.getToggleState());
            transport.setSource (source.get(), 32768, &readAhead, rate);
        }
    }

    void play()
    {
        if (source == nullptr) return;
        transport.setPosition (0);
        transport.start();
    }

    bool matches (const Item& it) const
    {
        if (folderState.selected != juce::File() && ! it.file.isAChildOf (folderState.selected)) return false;

        switch (typeBox.getSelectedId())
        {
            case 2: if (it.isPreset) return false; break;
            case 3: if (! it.isPreset) return false; break;
            case 4: if (! it.isPreset || it.type != "Serum") return false; break;
            case 5: if (! it.isPreset || it.type != "Vital") return false; break;
            case 6: if (! it.isPreset || ! it.type.startsWith ("VST")) return false; break;
            default: break;
        }

        const int key = keyBox.getSelectedId() - 2;
        if (key >= 0 && it.key != key) return false;

        const int lo = bpmMin.getText().getIntValue(), hi = bpmMax.getText().getIntValue();
        if ((lo > 0 || hi > 0) && (it.bpm <= 0 || it.bpm < lo || (hi > 0 && it.bpm > hi))) return false;

        const auto haystack = it.name + " " + it.type + " " + it.file.getFullPathName() + " " + it.details;
        for (auto& word : juce::StringArray::fromTokens (search.getText(), true))
            if (! haystack.containsIgnoreCase (word)) return false;
        return true;
    }

    // Rebuilds the visible rows, keeping the selection (or selecting the files given).
    void applyFilter (juce::Array<juce::File> selected = {})
    {
        const auto started = juce::Time::getMillisecondCounter();
        filterDirty = false;
        if (selected.isEmpty()) selected = selectedFiles();
        std::set<juce::String> wanted;
        for (auto& f : selected) wanted.insert (f.getFullPathName());

        visible.clear();
        for (size_t i = 0; i < items.size(); ++i)
            if (matches (items[i])) visible.push_back (i);

        const int column = table.getHeader().getSortColumnId();
        const bool forwards = table.getHeader().isSortedForwards();
        const bool numeric = column == lengthCol || column == bpmCol || column == keyCol || column == tuningCol;
        std::vector<juce::String> keys; // text sort keys, built once rather than on every comparison
        if (! numeric)
        {
            keys.resize (items.size());
            for (auto i : visible) keys[i] = cellText (items[i], column);
        }
        std::stable_sort (visible.begin(), visible.end(), [&] (size_t a, size_t b)
        {
            if (! forwards) std::swap (a, b);
            if (! numeric) return keys[a].compareNatural (keys[b]) < 0;
            const auto& x = items[a];
            const auto& y = items[b];
            if (column == lengthCol) return x.seconds < y.seconds;
            if (column == bpmCol) return x.bpm < y.bpm;
            if (column == keyCol) return x.key < y.key;
            return x.tuning < y.tuning;
        });

        // Keep the same file selected without replaying it.
        const juce::ScopedValueSetter<bool> guard (refreshing, true);
        table.deselectAllRows();
        table.updateContent();
        juce::SparseSet<int> rows;
        for (size_t i = 0; i < visible.size(); ++i)
            if (wanted.count (items[visible[i]].file.getFullPathName()) > 0)
                rows.addRange ({ (int) i, (int) i + 1 });
        table.setSelectedRows (rows, juce::dontSendNotification);
        table.resetAnchor (rows.isEmpty() ? -1 : rows[0]);
        table.repaint();
        updateStatus();
        lastFilterCost = juce::Time::getMillisecondCounter() - started;
        lastFilterEnd = juce::Time::getMillisecondCounter();
    }

    void updateStatus()
    {
        status.setText (juce::String ((int) visible.size()) + " of " + juce::String ((int) items.size()) + " items"
                          + (library.isScanning() ? "   Scanning..." : "")
                          + (roots.isEmpty() ? "   Add a folder, or drop one onto this window." : "")
                          + (deviceManager.getCurrentAudioDevice() == nullptr ? "   No audio device." : ""),
                        juce::dontSendNotification);
    }

    void timerCallback() override
    {
        const bool scanning = library.isScanning() || library.hasPending();
        auto found = library.drain();
        for (auto& it : found)
            if (seen.insert (it.file.getFullPathName()).second)
            {
                addToTree (it.file);
                items.push_back (std::move (it));
                filterDirty = true;
            }
        // Rebuilding the list of a large library takes a while, so while results are still arriving
        // do it at most about once a second, and never more than a third of the time.
        const auto now = juce::Time::getMillisecondCounter();
        if (filterDirty && (! scanning || now - lastFilterEnd >= juce::jmax (400u, lastFilterCost * 3)))
            applyFilter();
        else if (scanning != wasScanning) updateStatus();
        wasScanning = scanning;
        if (transport.isPlaying()) preview.repaint();
    }

    void rescan()
    {
        table.deselectAllRows();
        items.clear();
        visible.clear();
        seen.clear();
        allFolders.clearSubItems();
        for (auto& root : roots) allFolders.child (root, true, false);
        if (folderState.selected == juce::File())
            allFolders.setSelected (true, true, juce::dontSendNotification);
        library.scan (roots);
        applyFilter();
    }

    Library::Options libraryOptions() const
    {
        Library::Options o;
        o.subfolders = prefs.subfolders;
        o.presets = prefs.presets;
        o.hiddenFiles = prefs.hiddenFiles;
        return o;
    }

    // Applies everything that only affects how things look.
    void applyView()
    {
        auto& header = table.getHeader();
        header.setColumnVisible (typeCol, prefs.showType);
        header.setColumnVisible (lengthCol, prefs.showLength);
        header.setColumnVisible (bpmCol, prefs.showBpm);
        header.setColumnVisible (keyCol, prefs.showKey);
        header.setColumnVisible (tuningCol, prefs.showTuning);
        header.setColumnVisible (folderCol, prefs.showFolder);
        if (widePath != prefs.folderPath) // only on a change, to keep a width the user has dragged
        {
            widePath = prefs.folderPath;
            header.setColumnWidth (folderCol, widePath ? 250 : 110);
        }
        table.setRowHeight (prefs.rowHeight);

        const int selectedKey = juce::jmax (1, keyBox.getSelectedId());
        keyBox.clear (juce::dontSendNotification);
        keyBox.addItem ("Any key", 1);
        for (int k = 0; k < 24; ++k) keyBox.addItem (keyName (k), k + 2);
        keyBox.setSelectedId (selectedKey, juce::dontSendNotification);
        table.repaint();
    }

    // The header's own right-click menu can hide columns too.
    void readColumnVisibility()
    {
        const auto& header = table.getHeader();
        prefs.showType = header.isColumnVisible (typeCol);
        prefs.showLength = header.isColumnVisible (lengthCol);
        prefs.showBpm = header.isColumnVisible (bpmCol);
        prefs.showKey = header.isColumnVisible (keyCol);
        prefs.showTuning = header.isColumnVisible (tuningCol);
        prefs.showFolder = header.isColumnVisible (folderCol);
    }

    void applyTheme() { classic::apply (look, prefs.themeChoice()); }

    void applyPreferences (const Prefs& next)
    {
        const auto before = libraryOptions();
        const bool themeChanged = next.themeChoice() != prefs.themeChoice();
        prefs = next;
        autoPlay.setToggleState (prefs.autoPreview, juce::dontSendNotification);
        loop.setToggleState (prefs.loop, juce::dontSendNotification);
        if (source != nullptr) source->setLooping (prefs.loop);
        applyView();
        if (themeChanged) applyTheme();

        const auto after = libraryOptions();
        library.setOptions (after);
        if (before.subfolders != after.subfolders || before.presets != after.presets
             || before.hiddenFiles != after.hiddenFiles)
            rescan();
        else
            applyFilter();
        prefs.save (*settings);
        settings->saveIfNeeded();
    }

    void openPreferences()
    {
        if (prefsWindow != nullptr) { prefsWindow->toFront (true); return; }
        readColumnVisibility();
        preferences::Callbacks callbacks;
        juce::Component::SafePointer<MainComponent> safe (this);
        callbacks.apply = [safe] (const Prefs& p) { if (safe != nullptr) safe->applyPreferences (p); };
        callbacks.clearCache = [safe]
        {
            if (safe == nullptr) return;
            safe->library.clearCache();
            safe->rescan();
        };
        callbacks.close = [safe] // later, so the window is not deleted from inside its own button
        {
            juce::MessageManager::callAsync ([safe]
            {
                if (safe == nullptr) return;
                safe->prefsWindow.reset();
                if (auto* top = safe->getTopLevelComponent()) top->toFront (true); // take the keyboard back
                safe->table.grabKeyboardFocus();
            });
        };
        prefsWindow = std::make_unique<preferences::Window> (prefs, deviceManager, std::move (callbacks), *this);
    }

    // Menu for a sidebar folder; an empty File means "(All folders)".
    void showFolderMenu (const juce::File& folder, juce::Component* anchor)
    {
        const bool all = folder == juce::File();
       #if JUCE_WINDOWS
        const juce::String openText = "Open in Explorer";
       #elif JUCE_MAC
        const juce::String openText = "Open in Finder";
       #else
        const juce::String openText = "Open in File Manager";
       #endif
        juce::PopupMenu m;
        m.addSectionHeader (all ? juce::String ("All folders") : folder.getFileName());
        m.addItem (1, all ? "Rescan All" : "Rescan This Folder", ! roots.isEmpty());
        m.addItem (2, all ? "Re-read All" : "Re-read This Folder", ! roots.isEmpty());
        m.addSeparator();
        if (! all)
        {
            m.addItem (3, openText);
            m.addItem (4, "Copy Folder Path");
            m.addSeparator();
        }
        m.addItem (5, "Expand All");
        m.addItem (6, "Collapse All");
        m.addSeparator();
        m.addItem (7, "Add Folder...");
        if (! all) m.addItem (8, "Remove from Library", roots.contains (folder));

        auto options = juce::PopupMenu::Options();
        if (anchor != nullptr) options = options.withTargetComponent (anchor);
        m.showMenuAsync (options, [safe = juce::Component::SafePointer<MainComponent> (this), folder] (int choice)
        {
            if (safe != nullptr) safe->folderCommand (folder, choice);
        });
    }

    void folderCommand (const juce::File& folder, int choice)
    {
        const bool all = folder == juce::File();
        if (choice == 1 || choice == 2)
        {
            const bool force = choice == 2;
            if (! all) rescanFolder (folder, force);
            else
            {
                if (force) library.clearCache();
                rescan();
            }
        }
        else if (choice == 3)
        {
            if (! folder.isDirectory()) warn ("Open Folder", "This folder no longer exists.");
            else if (folder.hasFileExtension ("app")) folder.revealToUser(); // never launch a bundle
            else folder.startAsProcess();
        }
        else if (choice == 4) juce::SystemClipboard::copyTextToClipboard (folder.getFullPathName());
        else if (choice == 5 || choice == 6)
        {
            if (auto* node = allFolders.find (folder))
                node->visit ([this, choice] (FolderNode& n) { n.setOpen (choice == 5 || &n == &allFolders); });
        }
        else if (choice == 7) chooseFolder();
        else if (choice == 8 && roots.contains (folder))
        {
            roots.removeFirstMatchingValue (folder); // removes from the list only
            foldersChanged();
        }
    }

    void rescanFolder (const juce::File& folder, bool force)
    {
        if (! folder.isDirectory()) { rescan(); return; }
        {
            const juce::ScopedValueSetter<bool> guard (refreshing, true);
            table.deselectAllRows(); // row numbers are about to change
            visible.clear();
        }
        releasePreview();
        for (auto& it : items)
            if (it.file.isAChildOf (folder)) seen.erase (it.file.getFullPathName());
        items.erase (std::remove_if (items.begin(), items.end(),
                                     [&folder] (const Item& it) { return it.file.isAChildOf (folder); }),
                     items.end());
        if (folderState.selected.isAChildOf (folder) && ! folderState.selected.isDirectory())
            folderState.selected = folder;
        // Rebuild the branch so deleted subfolders disappear.
        allFolders.visit ([&folder] (FolderNode& n) { if (n.getFolder() == folder) n.clearSubItems(); });
        library.rescanFolder (folder, force);
        applyFilter();
    }

    // Only folders that hold sounds or presets (or lead to some) appear in the tree.
    void addToTree (const juce::File& file)
    {
        for (auto& root : roots)
            if (file.isAChildOf (root))
                allFolders.child (root, true, false).addPath (file.getParentDirectory());
    }

    void foldersChanged()
    {
        juce::StringArray paths;
        for (auto& f : roots) paths.add (f.getFullPathName());
        settings->setValue ("folders", paths.joinIntoString ("\n"));
        settings->saveIfNeeded();
        folderState.selected = juce::File();
        rescan();
    }

    void chooseFolder()
    {
        chooser = std::make_unique<juce::FileChooser> ("Add a sample or preset folder");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                              [this] (const juce::FileChooser& c)
                              {
                                  if (c.getResult().isDirectory())
                                  {
                                      roots.addIfNotAlreadyThere (c.getResult());
                                      foldersChanged();
                                  }
                              });
    }

    juce::StringArray getMenuBarNames() override { return { "File", "Options", "Help" }; }

    juce::PopupMenu getMenuForIndex (int index, const juce::String&) override
    {
        juce::PopupMenu m;
        if (index == 0)
        {
            m.addItem (addCmd, "Add Folder...");
            m.addItem (removeCmd, "Remove Selected Folder", roots.contains (folderState.selected));
            m.addItem (rescanCmd, "Rescan");
            m.addSeparator();
            m.addItem (quitCmd, "Exit");
        }
        else if (index == 1)
        {
            m.addItem (autoCmd, "Auto-preview", true, autoPlay.getToggleState());
            m.addItem (loopCmd, "Loop", true, loop.getToggleState());
            m.addSeparator();
            classic::addMenuItems (m, prefs.themeChoice(), darkCmd, themeCmd, colourCmd);
            m.addItem (prefsCmd, "Preferences...   Ctrl+,");
        }
        else m.addItem (aboutCmd, "About...");
        return m;
    }

    void menuItemSelected (int command, int) override
    {
        auto choice = prefs.themeChoice();
        if (classic::handleMenuCommand (command, choice, darkCmd, themeCmd, colourCmd))
        {
            prefs.setThemeChoice (choice);
            applyTheme();
        }
        else if (command == addCmd) chooseFolder();
        else if (command == removeCmd && roots.contains (folderState.selected))
        {
            roots.removeFirstMatchingValue (folderState.selected); // removes from the list only
            foldersChanged();
        }
        else if (command == rescanCmd) rescan();
        else if (command == quitCmd) juce::JUCEApplication::getInstance()->systemRequestedQuit();
        else if (command == autoCmd) autoPlay.triggerClick();
        else if (command == loopCmd) loop.triggerClick();
        else if (command == prefsCmd) openPreferences();
        else if (command == aboutCmd)
            warn ("About", "Samplite Explorer " APP_VERSION "\n\n" + formatSummary());
    }

    classic::Look& look;
    Prefs prefs;
    juce::AudioDeviceManager deviceManager;
    juce::AudioSourcePlayer player;
    juce::TimeSliceThread readAhead { "audio read-ahead" };
    std::unique_ptr<juce::AudioFormatReaderSource> source;
    juce::AudioTransportSource transport;

    Library library;
    std::unique_ptr<juce::PropertiesFile> settings;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Array<juce::File> roots;
    std::vector<Item> items;
    std::vector<size_t> visible;
    std::set<juce::String> seen;
    juce::StringArray dragFiles;
    juce::File loaded;
    bool refreshing = false, wasScanning = false, widePath = false, filterDirty = false;
    juce::uint32 lastFilterCost = 0, lastFilterEnd = 0;

    juce::MenuBarComponent menu;
    juce::TextButton addButton { "Add Folder..." }, playButton { "Play" }, stopButton { "Stop" };
    juce::TextEditor search, bpmMin, bpmMax;
    juce::ComboBox typeBox, keyBox;
    juce::Label searchLabel { {}, "Search:" }, bpmLabel { {}, "BPM:" }, toLabel { {}, "to" }, status;
    juce::ToggleButton autoPlay { "Auto-preview" }, loop { "Loop" };
    VolumeControl volume;
    juce::TooltipWindow tooltips { this, 600 };
    FolderState folderState;
    FolderNode allFolders { folderState, juce::File() };
    juce::TreeView folderTree;
    FileTable table;
    std::unique_ptr<juce::AlertWindow> dialog;
    Preview preview { library.formats, transport };
    juce::TextButton folderButton { juce::String ("Folder Actions  ") + juce::String::charToString (0x25bc) };
    std::unique_ptr<preferences::Window> prefsWindow;
};

class App : public juce::JUCEApplication
{
    struct Window : public juce::DocumentWindow
    {
        Window (const juce::StringArray& args, classic::Look& look)
            : juce::DocumentWindow ("Samplite Explorer", classic::pal().face, allButtons)
        {
            setUsingNativeTitleBar (false);
            setTitleBarHeight (20);
            setTitleBarTextCentred (false);
            auto* content = new MainComponent (args, look);
            setContentOwned (content, true);
            setResizable (true, false);
            setResizeLimits (760, 460, 4000, 3000);
            centreWithSize (getWidth(), getHeight());
            const auto state = content->savedWindowState();
            if (state.isNotEmpty()) restoreWindowStateFromString (state);
            setVisible (true);
        }
        ~Window() override
        {
            if (auto* content = dynamic_cast<MainComponent*> (getContentComponent()))
                content->storeWindowState (getWindowStateAsString());
        }
        void lookAndFeelChanged() override
        {
            juce::DocumentWindow::lookAndFeelChanged();
            setBackgroundColour (classic::pal().face);
        }
        // With no control focused (as after closing a dialog) keys arrive here.
        bool keyPressed (const juce::KeyPress& key) override
        {
            auto* content = getContentComponent();
            return (content != nullptr && content->keyPressed (key)) || juce::DocumentWindow::keyPressed (key);
        }
        void closeButtonPressed() override { JUCEApplication::getInstance()->systemRequestedQuit(); }
    };

public:
    const juce::String getApplicationName() override { return "Samplite Explorer"; }
    const juce::String getApplicationVersion() override { return APP_VERSION; }

    void initialise (const juce::String&) override
    {
        juce::LookAndFeel::setDefaultLookAndFeel (&look);
        window = std::make_unique<Window> (getCommandLineParameterArray(), look);
    }

    void shutdown() override
    {
        window.reset();
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
    }

private:
    classic::Look look;
    std::unique_ptr<Window> window;
};

START_JUCE_APPLICATION (App)
