// ShowSession.cpp: opening shows, saving edits, the 4 Hz housekeeping and the
// audio device choice, and the edits: drop to import, delete, move.
#include "ShowSession.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <utility>

#include "bigtop/BeatGrid.h"
#include "bigtop/Gain.h"
#include "bigtop/ShowEdits.h"
#include "Language.h"
#include "bigtop/MarkerExport.h"
#include "bigtop/io/EventLog.h"

#include <juce_audio_formats/juce_audio_formats.h>

namespace bigtop::app {

namespace {

const char* const kCheckHungText = NEEDS_TRANS("File check not answering (slow or hung disk?)");
constexpr int kTicksPerRetry = 8;            // 4 Hz tick -> device retry every 2 s
constexpr juce::uint32 kStallMs = 1000;      // running but no engine frames this long = stalled

bool typeAvailable(juce::AudioDeviceManager& devices, const juce::String& type) {
    for (auto* t : devices.getAvailableDeviceTypes())
        if (t->getTypeName() == type) return true;
    return false;
}

// The setup a stored device state names, read the way JUCE's
// initialiseFromXML reads it, so a device missing at launch can still be the
// desired one (JUCE forgets it once it fails to open).
juce::AudioDeviceManager::AudioDeviceSetup setupFromXml(const juce::XmlElement& xml) {
    juce::AudioDeviceManager::AudioDeviceSetup s;
    s.outputDeviceName = xml.getStringAttribute("audioOutputDeviceName");
    s.sampleRate = xml.getDoubleAttribute("audioDeviceRate", s.sampleRate);
    s.bufferSize = xml.getIntAttribute("audioDeviceBufferSize", s.bufferSize);
    s.outputChannels.parseString(xml.getStringAttribute("audioDeviceOutChans", "11"), 2);
    s.useDefaultOutputChannels = !xml.hasAttribute("audioDeviceOutChans");
    s.inputChannels.clear();
    s.useDefaultInputChannels = false;
    return s;
}

// An Offline session's socket: accepts everything, sends nothing.
// An Offline session's Ontime: every request gets no answer, nothing leaves the machine.
struct NoHttp : io::HttpGet {
    int get(const juce::String&, int) override { return 0; }
};

class DiscardOut : public io::UdpOut {
public:
    bool bind(const juce::String&) override { return true; }
    bool send(const juce::String&, const uint8_t*, int) override { return true; }
};

// Frames in a show FLAC, from its header; 0 when it cannot be read. Import thread.
int64_t flacFrames(const juce::File& file) {
    juce::AudioFormatManager formats;
    formats.registerFormat(new juce::FlacAudioFormat(), true);
    const std::unique_ptr<juce::AudioFormatReader> r(formats.createReaderFor(file));
    return r != nullptr ? r->lengthInSamples : 0;
}

}  // namespace

std::vector<io::NetAdapter> ShowSession::adapters() const { return fakeAdapters_ ? *fakeAdapters_ : io::listAdapters(); }

ShowSession::ShowSession(io::AppSettings& settings, juce::AudioDeviceManager& devices, const Offline* offline)
    : settings_(settings), devices_(devices), engine_(std::make_unique<Engine>(io::kEngineSampleRate)) {
    readThread_.startThread();
    if (offline != nullptr) {
        fakeAdapters_ = offline->adapters;
        fixedSavedTime_ = offline->savedTime;
        fakeGainReductionDb_ = offline->gainReductionDb;
        fakeOutputPeaks_ = offline->outputPeaks;
        fakeCheckFiles_ = offline->checkFiles;
        fakeMidiDevices_ = offline->midiDevices;
    }
    // The helper runs in its own process; this side only starts it and waits (BeatAnalysis.h).
    Offline::Analyse analyse;
    if (offline != nullptr) {
        analyse = offline->analyse;
        beatsAvailable_ = static_cast<bool>(analyse);
    } else {
        const auto helper = io::findAnalyzer();
        beatsAvailable_ = io::analyzerAvailable(helper);
        analyse = [helper](const juce::File& flac, const std::atomic<bool>& cancel) { return io::analyseFile(helper, flac, cancel); };
    }
    if (beatsAvailable_)
        beats_ = std::make_unique<BeatQueue>(
            [paths = beatPaths_, analyse](FileId id, const std::atomic<bool>& cancel) {
                juce::File flac;
                {
                    const std::lock_guard<std::mutex> lock(paths->mutex);
                    const auto it = paths->files.find(id);
                    if (it == paths->files.end()) return io::AnalysisResult{false, {}, "no such file"};
                    flac = it->second;
                }
                return analyse(flac, cancel);
            },
            [this](FileId id, const io::AnalysisResult& result) { beatsAnalysed(id, result); });
    midiMap_ = settings_.midiMap();
    if (offline == nullptr) midiInputs_ = std::make_unique<io::MidiInputs>([this](const io::MidiBinding& b) { midiPressed(b); });
    ontime_ = std::make_unique<io::OntimeClient>(offline == nullptr ? io::makeHttpGet()
                                                 : offline->http ? offline->http()
                                                                 : std::unique_ptr<io::HttpGet>(std::make_unique<NoHttp>()));
    // The lambda captures the engine, not this: the sender thread must not touch the session.
    sender_ = std::make_unique<io::ArtNetSender>([engine = engine_.get()] { return engine->snapshot(); },
                                                 offline != nullptr ? std::unique_ptr<io::UdpOut>(std::make_unique<DiscardOut>())
                                                                    : io::makeDatagramOut(),
                                                 true, [this] { return adapters(); });
    if (offline != nullptr) {  // no device is opened: nothing can play or be heard, the engine is driven by hand
        output_ = std::make_unique<io::AudioOutput>(*engine_, devices_);
        return;
    }

    // Outputs only, stereo. With a stored state JUCE opens that device, or a
    // default one if it is missing (which AudioOutput then mutes, see below).
    const auto stored = settings_.audioDeviceState();
    devices_.initialise(0, 2, stored.get(), true);
    output_ = std::make_unique<io::AudioOutput>(*engine_, devices_);

    const auto type = stored != nullptr ? stored->getStringAttribute("deviceType") : juce::String();
    const auto name = stored != nullptr ? stored->getStringAttribute("audioOutputDeviceName") : juce::String();
    const auto* open = devices_.getCurrentAudioDevice();
    if (stored != nullptr && open != nullptr && devices_.getCurrentAudioDeviceType() == type && open->getName() == name) {
        // The stored device opened: take its real setup (rate and buffer as opened).
        output_->setDesiredSetup(devices_.getAudioDeviceSetup(), type);
        hasDesired_ = true;
    } else if (name.isNotEmpty() && typeAvailable(devices_, type)) {
        // Missing at launch: keep wanting it; the fallback stays silent and it is retried.
        output_->setDesiredSetup(setupFromXml(*stored), type);
        hasDesired_ = true;
    } else if (open != nullptr) {
        // First launch, or the stored type is unknown on this machine (wanting
        // it would mute forever): what opened becomes the choice, and is
        // stored, so unplugging it later is reported and retried.
        output_->setDesiredSetup(devices_.getAudioDeviceSetup(), devices_.getCurrentAudioDeviceType());
        hasDesired_ = true;
        settings_.setAudioDeviceState(*stateXml());
    }
    // Otherwise the user chose "no device": nothing desired, nothing opened.
}

std::unique_ptr<juce::XmlElement> ShowSession::stateXml() const {
    if (auto xml = devices_.createStateXml()) return xml;
    // JUCE writes its state only for an explicitly chosen setup, not for the
    // default it opened on first launch; this mirrors its attribute names.
    const auto setup = devices_.getAudioDeviceSetup();
    auto xml = std::make_unique<juce::XmlElement>("DEVICESETUP");
    xml->setAttribute("deviceType", devices_.getCurrentAudioDeviceType());
    xml->setAttribute("audioOutputDeviceName", setup.outputDeviceName);
    xml->setAttribute("audioInputDeviceName", setup.inputDeviceName);
    xml->setAttribute("audioDeviceRate", setup.sampleRate);
    xml->setAttribute("audioDeviceBufferSize", setup.bufferSize);
    return xml;
}

ShowSession::~ShowSession() {
    beats_.reset();   // kills a running helper and joins its thread, within a second
    sender_.reset();  // its thread reads the engine
    // Joined before anything goes: a running conversion finishes (an import is
    // never left half written under its real name anyway, see Importer.h).
    // Every cancel first, then the joins: a hash still running must not hold back stopping ffmpeg.
    importCancel_->store(true);  // a running import (and its ffmpeg) stops within 100 ms, so quit never waits for it
    peaksCancel_->store(true);   // a running waveform read stops at its next block
    hashPool_.removeAllJobs(true, -1);
    importPool_.removeAllJobs(true, -1);
    peakPool_.removeAllJobs(true, -1);
    output_.reset();  // no audio callback may run while the show's sources go
}

bool ShowSession::quiet(std::string& error) {
    if (provider_ == nullptr) return true;
    // Every voice in the engine holds one of the provider's sources, and the
    // provider frees a source only once nothing can read it, so "no live
    // sources" is exactly "nothing of this show can play any more".
    provider_->collect(engine_->snapshot());
    if (provider_->liveSources() == 0) return true;
    // Without a playing device the engine stands still, so its sounds can
    // never finish and waiting would not help.
    error = (output_->running() ? tr("Sounds are still playing. Fade out, wait until all is silent, then try again.")
                                : tr("No audio device is playing, so this show's last sounds cannot finish. Get the audio device back (or restart the app), then try again."))
                .toStdString();
    return false;
}

bool ShowSession::open(const juce::File& dir, std::string& error, std::vector<juce::File>* backupsOnFailure) {
    if (!quiet(error)) return false;
    auto folder = std::make_unique<io::ShowFolder>(dir);
    auto result = folder->open(juce::Time::getCurrentTime());
    if (!result.show) {
        error = result.error;
        io::logEvent("Show open failed: " + dir.getFullPathName() + ": " + juce::String::fromUTF8(error.c_str()));
        if (backupsOnFailure != nullptr) *backupsOnFailure = result.loadableBackups;
        return false;
    }
    auto provider = std::make_unique<io::StreamingSourceProvider>(dir, readThread_);
    provider->setShow(*result.show);
    auto controller = std::make_unique<ShowController>(*engine_, *provider);
    controller->setShow(std::move(*result.show));
    const auto state = folder->loadState();
    controller->selectNext(state.nextIndex);

    // The old controller refers to the old provider, so it goes first.
    controller_ = std::move(controller);
    provider_ = std::move(provider);
    folder_ = std::move(folder);
    mode_ = state.mode;
    // Imports still running for the old show finish into its folder, but their
    // results must not touch this one.
    importToken_ = std::make_shared<int>(0);
    clipLatched_ = false;  // an over in the old show says nothing about this one
    // A new show starts its own baseline; a check still running for the old one is dropped by the token.
    fileSizes_.clear();
    fileProblems_.clear();
    checkRunning_ = false;
    lastCheckMs_ = uiMs();
    importing_.clear();
    pendingDrops_.clear();
    importErrors_.clear();
    peaksCancel_->store(true);  // the old show's waveform reads stop; their results are dropped by the token
    peaksCancel_ = std::make_shared<std::atomic<bool>>(false);
    importCancel_->store(true);  // likewise its imports: the file stays unfinished (Retry) in the old show
    importCancel_ = std::make_shared<std::atomic<bool>>(false);
    peaks_.clear();
    if (beats_ != nullptr) beats_->clear();  // the old show's analysis stops; its results are dropped
    {
        const std::lock_guard<std::mutex> lock(beatPaths_->mutex);
        beatPaths_->files.clear();
    }
    saveOk_ = true;
    saveText_.clear();
    settings_.setLastShow(dir);
    configureSender();
    // An audio file whose FLAC is missing but whose original is kept (an imported
    // zip, or a deleted audio/ file) is converted again: its rows say "importing..."
    // and GO is refused until done, exactly like a fresh drop.
    for (const FileId id : io::filesToRebuild(dir, controller_->show())) {
        const auto& files = controller_->show().files;
        const auto& entry = *std::find_if(files.begin(), files.end(), [&](const AudioFile& f) { return f.id == id; });
        convert(dir.getChildFile(juce::String::fromUTF8(entry.sourcePath.c_str())), id,
                dir.getChildFile(juce::String::fromUTF8(entry.path.c_str())), {});
    }
    // Files being rebuilt get theirs when the conversion is done (converted()).
    updateBeatQueue();  // before queueing: the show's mode came from state.json, and it may not be Edit
    for (const auto& f : controller_->show().files)
        if (!importing_.contains(f.id)) {
            readPeaksOf(f);
            queueBeats(f);
        }
    io::logEvent("Show opened: " + dir.getFullPathName());
    return true;
}

bool ShowSession::createNew(const juce::File& dir, std::string& error) {
    if (!quiet(error)) return false;  // before creating anything on disk
    return io::ShowFolder::createNew(dir, error) && open(dir, error, nullptr);
}

bool ShowSession::restoreBackupAndOpen(const juce::File& dir, const juce::File& backup, std::string& error) {
    if (!quiet(error)) return false;  // the broken show.json is replaced only if we can open
    if (!io::ShowFolder(dir).restoreBackup(backup)) {
        error = tr("The backup could not be restored.").toStdString();
        return false;
    }
    return open(dir, error, nullptr);
}

juce::File ShowSession::showDir() const { return folder_ != nullptr ? folder_->dir() : juce::File(); }

bool ShowSession::isOpen() const noexcept { return folder_ != nullptr; }

ShowController& ShowSession::controller() {
    jassert(isOpen());
    return *controller_;
}

const io::StreamingSourceProvider& ShowSession::sources() const {
    jassert(isOpen());
    return *provider_;
}

void ShowSession::saved(io::SaveResult result) {
    saveOk_ = result == io::SaveResult::Saved;
    if (!saveOk_) io::logEvent(result == io::SaveResult::WriteFailed ? "Save failed: the disk refused the write" : "Save failed: read back");
    switch (result) {
        case io::SaveResult::Saved:
            saveText_ = tr("Saved ") + (fixedSavedTime_.isNotEmpty() ? fixedSavedTime_ : juce::Time::getCurrentTime().formatted("%H:%M:%S"));
            break;
        case io::SaveResult::ReadBackFailed:
            saveText_ = tr("NOT SAVED: the show could not be read back");
            break;
        case io::SaveResult::WriteFailed:
            saveText_ = tr("NOT SAVED: the disk refused the write");
            break;
    }
}

void ShowSession::commit(Show edited) {
    jassert(isOpen());
    controller_->updateShow(std::move(edited));
    provider_->setShow(controller_->show());  // new steps get their heads before any GO
    configureSender();
    saved(folder_->save(controller_->show(), juce::Time::getCurrentTime()));
    // The next step keeps its id but may have moved, so its index is saved too;
    // a show.json failure must stay visible, so only a state failure on top of a
    // good save changes the text.
    const auto stateResult = folder_->saveState({controller_->nextIndex(), mode_});
    if (saveOk_ && stateResult != io::SaveResult::Saved) saved(stateResult);
}

void ShowSession::configureSender() {
    if (!isOpen()) return;
    const auto& st = controller_->show().settings;
    ontime_->configure(st.ontimeEnabled, juce::String::fromUTF8(st.ontimeHost.c_str()), st.ontimePort);  // no-op when unchanged
    const juce::String config = juce::String(st.artnetTarget) + "|" + settings_.artNetAdapter() + "|" + juce::String(st.timecodeFps);
    if (config == senderConfig_) return;  // configure() rebinds the socket, so only on a real change
    senderConfig_ = config;
    sender_->configure(juce::String(st.artnetTarget), settings_.artNetAdapter(), st.timecodeFps);
}

void ShowSession::setArtNetAdapter(const juce::String& address) {
    settings_.setArtNetAdapter(address);
    configureSender();
}

bool ShowSession::edit(Action action, const std::function<bool(Show&)>& change) {
    if (!isOpen() || !allowed(action)) return false;
    Show edited = controller_->show();
    if (!change(edited)) return false;
    commit(std::move(edited));
    return true;
}

bool ShowSession::keepFader(StepId id) {
    if (!isOpen() || !allowed(Action::KeepFader)) return false;
    const auto snap = engine_->snapshot();
    const auto* end = snap.voices + snap.numVoices;
    const auto* voice = std::find_if(snap.voices, end, [id](const VoiceState& v) { return v.key == id; });
    // The -inf stop folds to a silent programmed gain, which the level range cannot store.
    if (voice == end || voice->trim <= 0.0f) return false;
    const double trimDb = gainToDb(static_cast<double>(voice->trim));
    const auto& steps = controller_->show().steps;
    const auto step = std::find_if(steps.begin(), steps.end(), [id](const Step& s) { return s.id == id; });
    if (step == steps.end() || !step->sound) return false;  // a removed step has no level to store into
    if (!controller_->keepTrim(id)) {
        flash(tr("Engine busy, press again"));
        return false;
    }
    // The level heard may come from a later step's Level change, not the start step.
    return edit(Action::KeepFader, [&](Show& show) { return keepIntoShow(show, id, controller_->levelSetter(id), trimDb); });
}

void ShowSession::stateChanged() {
    jassert(isOpen());
    const auto result = folder_->saveState({controller_->nextIndex(), mode_});
    // A good state save must not hide a failed show.json save.
    if (result != io::SaveResult::Saved) saved(result);
}

ShowMode ShowSession::mode() const noexcept { return isOpen() ? mode_ : ShowMode::Edit; }

bool ShowSession::setMode(ShowMode mode) {
    if (!isOpen()) return false;
    // The engine's own word too: a pause the controller does not know about
    // (one left from another show) must not hide behind Show mode either.
    if (mode == ShowMode::Show && !controller_->show().settings.pauseInShow &&
        (controller_->paused() || engine_->snapshot().paused)) {
        flash(juce::String::fromUTF8(kShowRefusedPaused));
        return false;
    }
    mode_ = mode;
    updateBeatQueue();  // leaving Edit stops the helper before the new mode is in force
    stateChanged();
    // Drops hashed while drops were not allowed: added now, in drop order.
    if (bigtop::app::allowed(mode_, Action::DropFiles))
        for (auto& d : std::exchange(pendingDrops_, {})) hashed(d.files, d.hashes, d.index);
    return true;
}

bool ShowSession::allowed(Action action) {
    if (!isOpen()) return false;
    if (bigtop::app::allowed(mode_, action)) return true;
    // Say which mode refuses and the way out, so the operator is never left guessing.
    flash(mode_ == ShowMode::Show
              ? tr("Show mode: locked (hold a mode button for 2 s to leave)")
              : tr("Rehearsal mode: only levels and times can change (switch to Edit)"));
    return false;
}

void ShowSession::importFiles(const juce::StringArray& paths, int index) {
    if (!allowed(Action::DropFiles)) return;
    std::vector<juce::File> files;
    juce::StringArray refused, folders;
    for (const auto& path : paths) {
        const juce::File f(path);
        if (f.isDirectory())
            folders.add(f.getFileName());
        else if (io::isImportable(f) && f.existsAsFile())
            files.push_back(f);
        else
            refused.add(f.getFileName());
    }
    juce::StringArray notices;
    if (!folders.isEmpty()) notices.add(tr("Folders are not imported; drop the audio files: ") + folders.joinIntoString(", "));
    if (!refused.isEmpty()) notices.add(tr("Not added (only audio files: WAV, AIFF, FLAC, MP3, Ogg, and m4a, AAC, MP4, Opus, WMA with ffmpeg): ") + refused.joinIntoString(", "));
    if (!notices.isEmpty()) flash(notices.joinIntoString(" | "));
    if (files.empty()) return;
    // Only the token and the files cross threads; the show is touched in hashed().
    hashPool_.addJob([this, files, index, token = std::weak_ptr<int>(importToken_)] {
        std::vector<std::string> hashes;
        for (const auto& f : files) hashes.push_back(io::hashFile(f));
        juce::MessageManager::callAsync([this, files, hashes, index, token] {
            if (token.lock() != nullptr) hashed(files, hashes, index);
        });
    });
}

void ShowSession::hashed(const std::vector<juce::File>& files, const std::vector<std::string>& hashes, int index) {
    if (!bigtop::app::allowed(mode_, Action::DropFiles)) {
        // The mode left Edit since the drop: the show must not change now.
        pendingDrops_.push_back({files, hashes, index});
        size_t waiting = 0;
        for (const auto& d : pendingDrops_) waiting += d.files.size();
        flash((waiting == 1 ? tr("%1 dropped file waits for Edit mode") : tr("%1 dropped files wait for Edit mode"))
                  .replace("%1", juce::String(static_cast<int>(waiting))));
        return;
    }
    std::vector<DroppedFile> dropped;
    std::vector<juce::File> sources;  // parallel to dropped
    juce::StringArray unreadable;
    for (size_t i = 0; i < files.size(); ++i) {
        if (hashes[i].empty()) {
            unreadable.add(files[i].getFileName());
            continue;
        }
        dropped.push_back({files[i].getFileNameWithoutExtension().toStdString(), hashes[i]});
        sources.push_back(files[i]);
    }
    if (dropped.empty()) {  // nothing readable: no edit, no save
        flash(tr("Could not be read: ") + unreadable.joinIntoString(", "));
        return;
    }
    Show edited = controller_->show();
    const auto audioDir = folder_->audioDir();
    const auto out = addDroppedFiles(edited, index, dropped, io::kImportVersion, [&](const DroppedFile& d, const Show& show) {
        return "audio/" + io::chooseAudioTarget(audioDir, juce::String::fromUTF8(d.name.c_str()), show)
                              .getFileName()
                              .toStdString();
    });
    juce::StringArray notices;
    if (!unreadable.isEmpty()) notices.add(tr("Could not be read: ") + unreadable.joinIntoString(", "));
    if (!out.empty() && out.back().step == 0) notices.add(tr("Some files were not added: the show has no step ids left"));
    if (!notices.isEmpty()) flash(notices.joinIntoString(" | "));

    // Which files need converting, decided before the commit so the original's
    // place (sourcePath) is in show.json too. A known file whose audio is gone
    // (failed or crashed import) is imported again from this drop; one whose
    // audio is there is left alone.
    std::vector<bool> toConvert(out.size(), false);
    std::vector<std::pair<juce::File, std::string>> keepOnlyJobs;  // known files whose audio is fine but lack an original
    std::set<FileId> seen;
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i].step == 0 || !seen.insert(out[i].file).second) continue;
        auto& entry = *std::find_if(edited.files.begin(), edited.files.end(), [&](const AudioFile& f) { return f.id == out[i].file; });
        toConvert[i] = out[i].newFile || !folder_->dir().getChildFile(juce::String::fromUTF8(entry.path.c_str())).existsAsFile();
        // Any file lacking an original gets one from this drop, converted or not.
        if (entry.sourcePath.empty()) entry.sourcePath = io::sourcePathFor(entry.sourceHash, sources[i]);
        if (!toConvert[i]) keepOnlyJobs.emplace_back(sources[i], entry.sourcePath);
    }

    // In show.json before converting, so a crash mid-import leaves the step red, not lost.
    commit(std::move(edited));
    for (const auto& [src, rel] : keepOnlyJobs) keepOnly(src, rel);
    const auto& showFiles = controller_->show().files;
    for (size_t i = 0; i < out.size(); ++i) {
        if (!toConvert[i] || importing_.contains(out[i].file)) continue;
        const auto& entry = *std::find_if(showFiles.begin(), showFiles.end(),
                                          [&](const AudioFile& f) { return f.id == out[i].file; });
        convert(sources[i], out[i].file, folder_->dir().getChildFile(juce::String::fromUTF8(entry.path.c_str())), entry.sourcePath);
    }
}

void ShowSession::importToPad(const juce::File& file, int index) {
    if (!allowed(Action::AssignPad)) return;
    const auto& st = controller_->show().settings;
    if (index < 0 || index >= st.padRows * st.padCols) return;  // hidden pads cannot be assigned
    if (file.isDirectory()) {
        flash(tr("Folders are not imported; drop an audio file: ") + file.getFileName());
        return;
    }
    if (!io::isImportable(file) || !file.existsAsFile()) {
        flash(tr("Not added (only audio files: WAV, AIFF, FLAC, MP3, Ogg, and m4a, AAC, MP4, Opus, WMA with ffmpeg): ") + file.getFileName());
        return;
    }
    hashPool_.addJob([this, file, index, token = std::weak_ptr<int>(importToken_)] {
        const auto hash = io::hashFile(file);
        juce::MessageManager::callAsync([this, file, hash, index, token] {
            if (token.lock() != nullptr) padHashed(file, hash, index);
        });
    });
}

void ShowSession::padHashed(const juce::File& file, const std::string& hash, int index) {
    if (!bigtop::app::allowed(mode_, Action::AssignPad)) {
        flash(tr("Pad not assigned: Edit mode ended"));
        return;
    }
    if (hash.empty()) {
        flash(tr("Could not be read: ") + file.getFileName());
        return;
    }
    Show edited = controller_->show();
    // The grid may have shrunk while the file was hashed.
    if (index < 0 || index >= edited.settings.padRows * edited.settings.padCols) return;
    // fromJson can leave the vector shorter than the grid: grow it, never index past it.
    if (edited.pads.size() <= static_cast<size_t>(index)) edited.pads.resize(static_cast<size_t>(index) + 1);
    bool isNew = false;
    FileId id = 0;
    if (const auto known = findFileByHash(edited, hash, io::kImportVersion)) {
        id = *known;
    } else {
        id = addFile(edited, "audio/" + io::chooseAudioTarget(folder_->audioDir(), file.getFileNameWithoutExtension(), edited)
                                           .getFileName()
                                           .toStdString(),
                     hash, io::kImportVersion);
        isNew = true;
    }
    auto& entry = *std::find_if(edited.files.begin(), edited.files.end(), [&](const AudioFile& f) { return f.id == id; });
    const auto target = folder_->dir().getChildFile(juce::String::fromUTF8(entry.path.c_str()));
    // A known file with its audio gone is imported again, like a step drop.
    const bool needConvert = isNew || !target.existsAsFile();
    if (entry.sourcePath.empty()) entry.sourcePath = io::sourcePathFor(entry.sourceHash, file);
    const auto keepAs = entry.sourcePath;
    Pad& pad = edited.pads[static_cast<size_t>(index)];
    pad.file = id;
    pad.name = file.getFileNameWithoutExtension().toStdString();
    pad.startSeconds = 0.0;  // a new sound plays whole: the old range belonged to the old file
    pad.endSeconds.reset();
    commit(std::move(edited));  // in show.json before converting, as for steps
    if (!needConvert)
        keepOnly(file, keepAs);
    else if (!importing_.contains(id))
        convert(file, id, target, keepAs);
}

void ShowSession::convert(const juce::File& source, FileId file, const juce::File& target, const std::string& keepAs,
                          bool replaceTarget) {
    // The old audio's analysis must neither read the file being replaced nor land on the new audio;
    // converted() queues it again.
    if (beats_ != nullptr) beats_->forget(file);
    if (importing_.empty()) importsTotal_ = 0;  // a new batch
    ++importsTotal_;
    importing_.insert(file);
    importErrors_.erase(file);
    const auto showDir = folder_->dir();
    const int64_t oldFrames = provider_->fileLengthFrames(file);  // the length its beats were found in
    importPool_.addJob([this, source, file, target, showDir, keepAs, replaceTarget, oldFrames, token = std::weak_ptr<int>(importToken_),
                        options = io::ImportOptions{settings_.ffmpegPath(), importCancel_.get()}, cancel = importCancel_] {  // cancel keeps the flag alive
        if (replaceTarget && target.exists() && !target.deleteFile()) {
            const io::ImportResult inUse{false, (tr("The old file is in use: ") + target.getFullPathName()).toStdString()};
            juce::MessageManager::callAsync([this, file, inUse, token] {
                if (token.lock() != nullptr) converted(file, inUse);
            });
            return;
        }
        // The original first: it is what an export carries and what a rebuild starts from.
        // A failed copy only loses that convenience (export then falls back to the FLAC).
        if (!keepAs.empty()) io::keepOriginal(source, showDir, keepAs);
        target.getParentDirectory().createDirectory();  // audio/ may be gone (rebuild after a copy)
        const auto result = io::convertToShowAudio(source, target, [this, file, token](float p) {
            juce::MessageManager::callAsync([this, file, p, token] {
                if (token.lock() != nullptr && importing_.count(file) != 0) importProgress_[file] = p;
            });
        }, options);
        const int64_t newFrames = result.ok ? flacFrames(target) : 0;
        juce::MessageManager::callAsync([this, file, result, oldFrames, newFrames, token] {
            if (token.lock() != nullptr) converted(file, result, oldFrames, newFrames);
        });
    });
}

void ShowSession::keepOnly(const juce::File& source, const std::string& keepAs) {
    // On the import thread, after any running conversion: copying a big file must not stall the UI.
    importPool_.addJob([source, showDir = folder_->dir(), keepAs] { io::keepOriginal(source, showDir, keepAs); });
}

void ShowSession::converted(FileId file, const io::ImportResult& result, int64_t oldFrames, int64_t newFrames) {
    importing_.erase(file);
    importProgress_.erase(file);
    fileSizes_.erase(file);  // a new conversion is a new baseline
    fileProblems_.erase(file);
    if (!result.ok) {
        importErrors_[file] = result.error;
        io::logEvent("Import failed: " + fileUser(file) + ": " + juce::String::fromUTF8(result.error.c_str()));
    }
    // Only now can the provider load the head, which makes the step playable.
    provider_->setShow(controller_->show());
    const auto findFile = [this, file] {
        const auto& files = controller_->show().files;
        return std::find_if(files.begin(), files.end(), [file](const AudioFile& f) { return f.id == file; });
    };
    auto entry = findFile();
    if (!result.ok || entry == controller_->show().files.end()) return;
    // Beats belong to the audio they were found in. The same original converts to the same length,
    // so an unknown old length (no head loaded) keeps them; only a real change drops them.
    if (entry->beats && oldFrames > 0 && newFrames != oldFrames) {
        const bool handEdits = !entry->beats->handBars.empty();
        Show edited = controller_->show();
        for (auto& f : edited.files)
            if (f.id == file) f.beats.reset();
        commit(std::move(edited));
        if (handEdits) flash(tr("Beats analysed again: bar changes were dropped"));
        entry = findFile();
    }
    readPeaksOf(*entry);
    queueBeats(*entry);
}

void ShowSession::queueBeats(const AudioFile& file) {
    if (beats_ == nullptr || file.beats) return;
    {
        const std::lock_guard<std::mutex> lock(beatPaths_->mutex);
        beatPaths_->files[file.id] = folder_->dir().getChildFile(juce::String::fromUTF8(file.path.c_str()));
    }
    beats_->enqueue(file.id);  // runs only while updateBeatQueue() lets it
}

void ShowSession::updateBeatQueue() {
    if (beats_ != nullptr) beats_->setActive(isOpen() && mode_ == ShowMode::Edit && settings_.beatDetection());
}

void ShowSession::setBeatDetection(bool on) {
    settings_.setBeatDetection(on);
    updateBeatQueue();
}

BeatState ShowSession::beatState(FileId file) const {
    if (!beatsAvailable_) return BeatState::Unavailable;
    if (!settings_.beatDetection()) return BeatState::Off;
    if (isOpen())
        for (const auto& f : controller_->show().files)
            if (f.id == file && f.beats) return f.beats->beats.empty() ? BeatState::NoneFound : BeatState::Done;
    return beats_->state(file);
}

const BeatGrid* ShowSession::beatGrid(FileId file) const {
    if (!isOpen() || !settings_.beatDetection()) return nullptr;
    for (const auto& f : controller_->show().files)
        if (f.id == file) return f.beats ? &*f.beats : nullptr;
    return nullptr;
}

double ShowSession::snapTime(FileId file, double seconds) const {
    if (!isOpen()) return seconds;
    return snapped(beatGrid(file), seconds, controller_->show().settings.snap);
}

bool ShowSession::applyBeatEdit(FileId file, const BeatEditRequest& request) {
    if (request.kind == BeatEditRequest::AnalyseAgain && isOpen() && mode_ == ShowMode::Edit && beats_ != nullptr) {
        // A failed file has no grid to drop (and so nothing to commit): it only runs again.
        const auto& files = controller_->show().files;
        const auto it = std::find_if(files.begin(), files.end(), [file](const AudioFile& f) { return f.id == file; });
        if (it != files.end() && !it->beats) {
            beats_->forget(file);
            queueBeats(*it);
            return true;
        }
    }
    const bool done = edit(Action::EditStructure, [&](Show& show) {
        for (auto& f : show.files) {
            if (f.id != file || !f.beats) continue;
            switch (request.kind) {
                case BeatEditRequest::BarStartsHere: barStartsHere(*f.beats, request.beat); break;
                case BeatEditRequest::BarsOfN: barsOfN(*f.beats, request.beat, request.n); break;
                case BeatEditRequest::ClearToNextBar: clearBeats(*f.beats, request.beat); break;
                case BeatEditRequest::UndoBarChanges: resetHandEdits(*f.beats); break;
                case BeatEditRequest::AnalyseAgain: f.beats.reset(); break;
            }
            return true;
        }
        return false;
    });
    if (done && request.kind == BeatEditRequest::AnalyseAgain && beats_ != nullptr) {
        beats_->forget(file);  // a failure of the first run must not keep the second away
        for (const auto& f : controller_->show().files)
            if (f.id == file) queueBeats(f);
    }
    return done;
}

void ShowSession::beatsAnalysed(FileId file, const io::AnalysisResult& result) {
    if (!isOpen()) return;
    const auto& files = controller_->show().files;
    const auto entry = std::find_if(files.begin(), files.end(), [file](const AudioFile& f) { return f.id == file; });
    if (entry == files.end()) return;  // the file left the show meanwhile
    if (!result.ok) {
        const auto who = fileUser(file);
        io::logEvent("Beat analysis failed: " + (who.isNotEmpty() ? who : juce::String::fromUTF8(entry->path.c_str())) + ": " +
                     juce::String::fromUTF8(result.error.c_str()));
        return;
    }
    if (entry->beats) return;  // a grid arrived another way meanwhile: it wins
    if (mode_ != ShowMode::Edit) {
        // Posted just before Edit mode ended: no show edit outside Edit mode, so it runs again there.
        queueBeats(*entry);
        return;
    }
    // Through commit like any edit: updateShow posts nothing to the engine for a file's data, so a
    // sound playing this file is untouched.
    Show edited = controller_->show();
    for (auto& f : edited.files)
        if (f.id == file) f.beats = BeatGrid{result.beats.beats, result.beats.downbeats, {}};
    commit(std::move(edited));
}

void ShowSession::readPeaksOf(const AudioFile& file) {
    const auto flac = folder_->dir().getChildFile(juce::String::fromUTF8(file.path.c_str()));
    peakPool_.addJob([this, flac, id = file.id, cancel = peaksCancel_, token = std::weak_ptr<int>(importToken_)] {
        auto peaks = std::make_shared<const io::Peaks>(io::readPeaks(flac, cancel.get()));
        if (peaks->frames == 0) return;  // unreadable or cancelled: the bar stays plain
        juce::MessageManager::callAsync([this, id, peaks, token] {
            if (token.lock() != nullptr) peaks_[id] = peaks;
        });
    });
}

void ShowSession::readPeaksRange(FileId file, int64_t start, int64_t end, int points, std::shared_ptr<std::atomic<bool>> cancel,
                                 std::function<void(io::Peaks)> done) {
    if (!isOpen()) return;
    const auto& files = controller_->show().files;
    const auto it = std::find_if(files.begin(), files.end(), [file](const AudioFile& f) { return f.id == file; });
    if (it == files.end()) return;
    const auto flac = folder_->dir().getChildFile(juce::String::fromUTF8(it->path.c_str()));
    peakPool_.addJob([flac, start, end, points, done = std::move(done), cancel = std::move(cancel), token = std::weak_ptr<int>(importToken_)] {
        if (cancel->load()) return;  // replaced before it began
        auto peaks = io::readPeaksRange(flac, start, end, points, cancel.get());
        juce::MessageManager::callAsync([done, peaks = std::move(peaks), token] {
            if (token.lock() != nullptr) done(peaks);
        });
    });
}

std::shared_ptr<const io::Peaks> ShowSession::peaks(FileId file) const {
    const auto it = peaks_.find(file);
    return it != peaks_.end() ? it->second : nullptr;
}

void ShowSession::deleteStep(int index) {
    if (!allowed(Action::Delete)) return;
    const auto& steps = controller_->show().steps;
    if (index < 0 || index >= static_cast<int>(steps.size())) return;
    Show edited = controller_->show();
    removeStep(edited, steps[static_cast<size_t>(index)].id);  // keeps its file (design 7.2)
    commit(std::move(edited));
}

bool ShowSession::assignStepToPad(StepId step, int pad) {
    if (!isOpen()) return false;
    const auto& steps = controller_->show().steps;
    const auto it = std::find_if(steps.begin(), steps.end(), [step](const Step& s) { return s.id == step; });
    if (it == steps.end()) return false;
    if (!it->sound) {
        flash(tr("A fade step has no sound to put on a pad"));
        return false;
    }
    const Sound sound = *it->sound;
    const std::string name = it->name;
    return edit(Action::AssignPad, [&](Show& show) {
        if (pad < 0 || pad >= show.settings.padRows * show.settings.padCols) return false;
        if (show.pads.size() <= static_cast<size_t>(pad)) show.pads.resize(static_cast<size_t>(pad) + 1);
        Pad& p = show.pads[static_cast<size_t>(pad)];
        p.file = sound.file;  // the same file entry: nothing is imported again
        p.name = name;
        p.startSeconds = sound.startSeconds;
        p.endSeconds = sound.endSeconds;
        return true;
    });
}

void ShowSession::moveStep(int from, int to) {
    if (!allowed(Action::Reorder)) return;
    const auto& steps = controller_->show().steps;
    if (from < 0 || from >= static_cast<int>(steps.size()) || from == to) return;
    Show edited = controller_->show();
    bigtop::moveStep(edited, steps[static_cast<size_t>(from)].id, to);
    commit(std::move(edited));
}

std::optional<StepId> ShowSession::addFadeStep() {
    if (!isOpen() || !allowed(Action::EditStructure)) return std::nullopt;
    Show edited = controller_->show();
    const auto id = allocateStepId(edited);
    if (!id) {
        flash(tr("No step ids left"));
        return std::nullopt;
    }
    Step step = makeStep(*id, edited.settings, std::nullopt);
    step.name = "Fade";
    // Index NEXT+1 is "after NEXT"; insertSteps clamps it when NEXT is the last step or past the end.
    insertSteps(edited, controller_->nextIndex() + 1, {std::move(step)});
    commit(std::move(edited));
    return id;
}

bool ShowSession::importing(FileId file) const { return importing_.contains(file); }

juce::String ShowSession::importError(FileId file) const {
    const auto it = importErrors_.find(file);
    return it != importErrors_.end() ? juce::String::fromUTF8(it->second.c_str()) : juce::String();
}

io::OutputPeaks ShowSession::outputPeaks() { return fakeOutputPeaks_ ? fakeOutputPeaks_() : output_->takePeaks(); }

void ShowSession::tick() {
    if (provider_ != nullptr) provider_->collect(engine_->snapshot());
    // The limiter holds its deepest reduction until read, so sampling at 4 Hz
    // misses no over, even one the release has undone between two ticks.
    const float reductionDb = fakeGainReductionDb_ ? fakeGainReductionDb_() : output_->takePeakReductionDb();
    if (reductionDb > kClipThresholdDb) {
        clipLatched_ = true;  // stays lit until resetClip(): an over seen once is not missed
    }
    if (++ticks_ % kTicksPerRetry == 0 && !settingsOpen_) output_->retryIfLost();
    // While not running the clock restarts, so a device coming back is not
    // reported stalled before its first callbacks.
    // The lost device stays in the banner exactly as long as it is gone.
    const bool lost = !output_->running() && hasDesired_;
    if (lost != loggedLost_) {
        io::logEvent(lost ? "Audio device lost" : "Audio device running: " + status().audioText);
        loggedLost_ = lost;
    }
    logStates();
    const auto isLost = [](const AlertEntry& a) { return a.kind == AlertKind::DeviceLost; };
    if (!lost) std::erase_if(alerts_, isLost);
    else if (std::none_of(alerts_.begin(), alerts_.end(), isLost))
        alert(AlertKind::DeviceLost, tr("Audio device lost \xe2\x80\x94 retrying"));
    const auto now = uiMs();
    std::erase_if(alerts_, [now](const AlertEntry& a) { return a.kind != AlertKind::DeviceLost && now - a.ms >= kAlertMs; });
    if (checkRunning_ && now - checkStartedMs_ >= kCheckHungMs) {
        // Given up on: its late answer is dropped and the next check waits a whole interval.
        ++checkSerial_;
        checkRunning_ = false;
        lastCheckMs_ = now;
        checkHung_ = true;
    }
    // At the cap no new check can start, so nothing would ever report the disk again.
    if (checksInFlight_->load() >= kMaxChecksInFlight) checkHung_ = true;
    if (checkHung_) {
        // Sticky until a check answers: refreshed in place, so it neither expires nor jumps ahead of newer problems.
        const auto hung = std::find_if(alerts_.begin(), alerts_.end(), [](const AlertEntry& a) { return a.text == tr(kCheckHungText); });
        if (hung != alerts_.end()) hung->ms = now;
        else alert(AlertKind::MissingFile, tr(kCheckHungText));
    }
    if (isOpen() && now - lastCheckMs_ >= kFileCheckMs) checkFilesNow();
    ontime_->tick(now);
    if (ontime_->takeStartFailure()) alert(AlertKind::Ontime, tr("Ontime did not answer: ") + ontime_->lastError());
    const auto frames = engine_->snapshot().framesProcessed;
    if (frames != lastFrames_ || !output_->running()) {
        lastFrames_ = frames;
        lastAdvanceMs_ = uiMs();
    }
}

ShowSession::Status ShowSession::status() const {
    Status s;
    const bool running = output_->running();
    const bool stalled = running && uiMs() - lastAdvanceMs_ >= kStallMs;
    s.audioOk = running && !stalled;
    s.audioText = s.audioOk     ? tr("Audio OK")
                  : stalled     ? tr("Audio: device stalled")
                  : hasDesired_ ? tr("Audio: device lost \xe2\x80\x94 retrying")
                                : tr("Audio: no device");
    s.clip = clipLatched_;
    s.droppedStarts = engine_->snapshot().droppedStarts;
    s.dropouts = provider_ != nullptr ? provider_->dropouts() : 0;
    s.saveOk = saveOk_;
    s.saveText = saveText_;
    if (folder_ != nullptr) s.showName = folder_->dir().getFileName();
    if (uiMs() - flashMs_ < kFlashMs) s.message = flashText_;
    else if (!importing_.empty()) s.message = importStatusText(importsTotal_ - static_cast<int>(importing_.size()), importsTotal_);
    return s;
}

Snapshot ShowSession::snapshot() const noexcept { return engine_->snapshot(); }

void ShowSession::flash(const juce::String& text) {
    io::logEvent("Notice: " + text);  // refusals (GO while paused, a locked mode) land here too
    flashText_ = text;
    flashMs_ = uiMs();
}

std::vector<ShowSession::FileState> ShowSession::statFiles(const std::vector<juce::File>& files) {
    std::vector<FileState> out;
    for (const auto& f : files) out.push_back(f.existsAsFile() ? FileState{true, f.getSize()} : FileState{});
    return out;
}

void ShowSession::checkFilesNow() {
    if (!isOpen() || checkRunning_) return;  // one at a time: a slow disk must not pile checks up
    // shortcut: hung checks are left running up to kMaxChecksInFlight; a disk that eats more stays unchecked until one answers.
    if (checksInFlight_->load() >= kMaxChecksInFlight) return;
    lastCheckMs_ = uiMs();
    checkStartedMs_ = lastCheckMs_;
    const auto& show = controller_->show();
    std::vector<FileId> ids;
    std::vector<juce::File> files;
    for (const auto& f : show.files) {
        if (importing_.count(f.id) != 0) continue;  // still being written
        ids.push_back(f.id);
        files.push_back(folder_->dir().getChildFile(juce::String::fromUTF8(f.path.c_str())));
    }
    checkRunning_ = true;
    ++*checksInFlight_;
    const bool started = juce::Thread::launch([this, ids, files, serial = ++checkSerial_, check = fakeCheckFiles_,
                                               inFlight = checksInFlight_, token = std::weak_ptr<int>(importToken_)] {
        auto states = check ? check(files) : statFiles(files);
        juce::MessageManager::callAsync([this, serial, ids, states = std::move(states), token] {
            if (token.lock() != nullptr) filesChecked(serial, ids, states);
        });
        --*inFlight;
    });
    if (!started) {  // no thread to be had: try again at the next interval
        --*checksInFlight_;
        checkRunning_ = false;
    }
}

juce::String ShowSession::fileUser(FileId file) const {
    const auto& show = controller_->show();
    for (size_t i = 0; i < show.steps.size(); ++i)
        if (show.steps[i].sound && show.steps[i].sound->file == file)
            return tr("Step %1 '%2'").replace("%1", juce::String(static_cast<int>(i) + 1)).replace("%2", juce::String::fromUTF8(show.steps[i].name.c_str()));
    for (size_t i = 0; i < show.pads.size(); ++i)
        if (show.pads[i].file && *show.pads[i].file == file)
            return tr("Pad %1 '%2'").replace("%1", juce::String(static_cast<int>(i) + 1)).replace("%2", juce::String::fromUTF8(show.pads[i].name.c_str()));
    return {};
}

std::vector<juce::String> ShowSession::checkReport() const {
    std::vector<juce::String> out;
    if (!isOpen()) return out;
    const auto& show = controller_->show();
    std::vector<juce::String> imports;
    for (const auto& f : show.files) {
        const auto user = fileUser(f.id);
        if (user.isEmpty()) continue;  // a file nothing plays cannot hurt the show
        if (importing_.count(f.id) != 0) imports.push_back(user + tr(": still importing"));
        else if (const auto e = importErrors_.find(f.id); e != importErrors_.end())
            imports.push_back(user + tr(": import failed: ") + juce::String::fromUTF8(e->second.c_str()));
        else if (const auto p = fileProblems_.find(f.id); p != fileProblems_.end() && p->second)
            out.push_back(user + tr(": file changed"));
        else if (p != fileProblems_.end() || !provider_->fileUsable(f.id))
            out.push_back(user + tr(": file missing"));
    }
    // Steps and pads that name a file the show does not have at all.
    const auto known = [&](FileId id) { return std::any_of(show.files.begin(), show.files.end(), [id](const AudioFile& f) { return f.id == id; }); };
    for (size_t i = 0; i < show.steps.size(); ++i)
        if (show.steps[i].sound && !known(show.steps[i].sound->file))
            out.push_back(tr("Step %1 '%2'").replace("%1", juce::String(static_cast<int>(i) + 1)).replace("%2", juce::String::fromUTF8(show.steps[i].name.c_str())) + tr(": file missing"));
    for (size_t i = 0; i < show.pads.size(); ++i)
        if (show.pads[i].file && !known(*show.pads[i].file))
            out.push_back(tr("Pad %1 '%2'").replace("%1", juce::String(static_cast<int>(i) + 1)).replace("%2", juce::String::fromUTF8(show.pads[i].name.c_str())) + tr(": file missing"));
    if (checkHung_) out.push_back(tr(kCheckHungText));
    const auto midi = midiDevices();
    for (const auto& [target, binding] : midiMap_.entries())
        if (!midi.contains(binding.device))
            out.push_back(fill(tr("MIDI: %1 not connected (%2)"), {binding.device, midiControlName(target)}));
    if (const auto* log = io::eventLog(); log != nullptr && !log->writable()) out.push_back(tr("Logs cannot be written"));
    if (const auto ff = settings_.ffmpegPath(); ff.isNotEmpty() && !io::isFfmpegFile(ff))
        out.push_back(fill(tr("ffmpeg not found at %1"), {ff}));
    out.insert(out.end(), imports.begin(), imports.end());
    const auto s = status();
    if (!s.audioOk) out.push_back(s.audioText);
    if (ontime_->state() == io::OntimeClient::State::Error) out.push_back(tr("Ontime: ") + ontime_->lastError());
    const auto art = sender_->status();
    if (art.state == io::ArtNetStatus::State::Error) out.push_back(art.text);
    return out;
}

void ShowSession::filesChecked(int serial, const std::vector<FileId>& ids, const std::vector<FileState>& states) {
    if (serial != checkSerial_) return;  // a check given up on as hung: a newer one decides
    checkRunning_ = false;
    checkHung_ = false;
    std::erase_if(alerts_, [](const AlertEntry& a) { return a.text == tr(kCheckHungText); });
    for (size_t i = 0; i < ids.size() && i < states.size(); ++i) {
        const FileId id = ids[i];
        const auto& st = states[i];
        const auto base = fileSizes_.find(id);
        if (st.exists && base == fileSizes_.end()) fileSizes_[id] = st.size;
        const bool changed = st.exists && base != fileSizes_.end() && base->second != st.size;
        if (!st.exists || changed) {
            const auto user = fileUser(id);
            // Only files the show plays matter, and each is named once until it is fine again.
            if (fileProblems_.insert_or_assign(id, changed).second && user.isNotEmpty())
                alert(AlertKind::MissingFile, user + (changed ? tr(": file changed") : tr(": file missing")));
        } else {
            fileProblems_.erase(id);
        }
    }
}

bool ShowSession::canRetry(FileId file) const {
    if (!isOpen()) return false;
    const auto& files = controller_->show().files;
    const auto f = std::find_if(files.begin(), files.end(), [file](const AudioFile& a) { return a.id == file; });
    return f != files.end() && !f->sourcePath.empty();
}

bool ShowSession::retryImport(FileId file) {
    if (!isOpen() || !allowed(Action::EditStructure) || importing_.count(file) != 0) return false;
    // Only a red file: Retry deletes the old copy, which must never hit one that plays.
    if (provider_->fileUsable(file) && importErrors_.count(file) == 0 && fileProblems_.count(file) == 0) return false;
    const auto& files = controller_->show().files;
    const auto f = std::find_if(files.begin(), files.end(), [file](const AudioFile& a) { return a.id == file; });
    if (f == files.end() || f->sourcePath.empty()) {
        flash(tr("No copy of the original is kept: drop the file again"));
        return false;
    }
    const auto original = folder_->dir().getChildFile(juce::String::fromUTF8(f->sourcePath.c_str()));
    if (!original.existsAsFile()) {
        flash(tr("The original file is gone: ") + original.getFullPathName());
        return false;
    }
    // A killed import leaves a half-written file, and the importer never overwrites one,
    // so the import job deletes it first: on the import thread, as a slow disk must not stall the UI.
    convert(original, file, folder_->dir().getChildFile(juce::String::fromUTF8(f->path.c_str())), {}, true);
    return true;
}

juce::String importStatusText(int done, int total) {
    if (total <= 0 || done >= total) return {};
    return tr("Importing %1 of %2").replace("%1", juce::String(done + 1)).replace("%2", juce::String(total));
}

juce::File ShowSession::browseStart() const {
    const auto parent = juce::File(settings_.lastShowPath()).getParentDirectory();
    return settings_.lastShowPath().isNotEmpty() && parent.isDirectory()
               ? parent
               : juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
}

std::optional<io::MidiTarget> ShowSession::learnMidi(const io::MidiTarget& target, const io::MidiBinding& binding) {
    const auto lost = midiMap_.learn(target, binding);
    settings_.setMidiMap(midiMap_);
    return lost;
}

void ShowSession::clearMidi(const io::MidiTarget& target) {
    midiMap_.clear(target);
    settings_.setMidiMap(midiMap_);
}

juce::StringArray ShowSession::midiDevices() const {
    if (midiInputs_ != nullptr) return midiInputs_->connected();
    juce::StringArray out;
    for (const auto& d : fakeMidiDevices_) out.add(d);
    return out;
}

void ShowSession::midiPressed(const io::MidiBinding& binding) {
    if (midiLearner) {
        const auto learner = midiLearner;  // the learner may clear itself
        learner(binding);
        return;
    }
    const auto target = midiMap_.find(binding);
    if (!target || !onMidi) return;
    // A desk can send one button twice in a burst (a scene recall): without this, Pause would
    // resume at once and a pad would stop again.
    const auto now = uiMs();
    if (lastMidi_ && *lastMidi_ == binding && now - lastMidiMs_ < kMidiRepeatMs) return;
    lastMidi_ = binding;
    lastMidiMs_ = now;
    onMidi(*target);
}

juce::String midiControlName(const io::MidiTarget& t) {
    switch (t.control) {
        case io::MidiControl::Go: return tr("GO");
        case io::MidiControl::FadeOut: return tr("Fade out");
        case io::MidiControl::Pause: return tr("Pause");
        case io::MidiControl::Pad: return fill(tr("Pad %1"), {juce::String(t.pad + 1)});
    }
    return {};
}

juce::String ShowSession::exportMarkers(const juce::File& csv) {
    if (!isOpen()) return {};
    const auto text = onyxMarkerCsv(controller_->show(), [this](FileId f) {
        return static_cast<double>(std::max<int64_t>(provider_->fileLengthFrames(f), 0)) / io::kEngineSampleRate;
    });
    if (!csv.replaceWithText(juce::String::fromUTF8(text.c_str()), false, false, nullptr))
        return tr("Export failed: ") + csv.getFullPathName();
    io::logEvent("Markers exported: " + csv.getFullPathName());
    return tr("Exported: ") + csv.getFullPathName();
}

juce::String ShowSession::importMarkers(StepId id, const juce::File& csv) {
    const auto refused = [](const juce::String& why) { return fill(tr("Cannot import markers: %1"), {why}); };
    if (!isOpen() || !allowed(Action::EditStructure)) return refused(tr("only in Edit mode"));
    const auto& steps = controller_->show().steps;
    const auto it = std::find_if(steps.begin(), steps.end(), [id](const Step& s) { return s.id == id; });
    if (it == steps.end() || !it->sound) return refused(tr("this step has no sound"));
    // A marker list is a few kB; anything far bigger is not one (and must not stall the UI).
    if (!csv.existsAsFile() || csv.getSize() > 4 * 1024 * 1024) return refused(csv.getFileName());
    const FileId file = it->sound->file;
    const double seconds = static_cast<double>(std::max<int64_t>(provider_->fileLengthFrames(file), 0)) / io::kEngineSampleRate;
    const auto r = importMarkerCsv(csv.loadFileAsString().toStdString(), *it, seconds, controller_->show().settings.timecodeFps);
    if (!r.error.empty()) return refused(juce::String::fromUTF8(r.error.c_str()));
    int added = 0;
    edit(Action::EditStructure, [&](Show& show) {
        for (auto& f : show.files)
            if (f.id == file) added = mergeMarkers(f, r.markers);
        return added > 0;
    });
    return fill(tr("%1 markers imported, %2 skipped"), {juce::String(added), juce::String(r.skipped)});
}

void ShowSession::logStates() {
    if (midiInputs_ != nullptr) {
        // MidiInputs rescans every 3 s; only a change of the list is written.
        const auto midi = midiInputs_->connected();
        if (midi != loggedMidi_) {
            io::logEvent("MIDI inputs: " + (midi.isEmpty() ? juce::String("none") : midi.joinIntoString(", ")));
            loggedMidi_ = midi;
        }
    }
    if (auto* log = io::eventLog(); log != nullptr && uiMs() - loggedFlushMs_ >= 1000) {
        log->flushRepeats();  // a repeat count goes out once its window is over, even if the line never comes back
        loggedFlushMs_ = uiMs();
    }
    // Only changes are written, so a steady state costs nothing; the log's repeat window catches flapping.
    const auto onState = ontime_->state();
    if (onState != loggedOntime_) {
        static const char* const names[] = {"off", "checking", "connected", "error"};
        io::logEvent(juce::String("Ontime: ") + names[static_cast<int>(onState)] +
                     (onState == io::OntimeClient::State::Error ? ": " + ontime_->lastError() : juce::String()));
        loggedOntime_ = onState;
    }
    const auto art = sender_->status();
    // Idle and Sending change with every timecode sound: only an error and its end are news.
    const bool artError = art.state == io::ArtNetStatus::State::Error;
    if (artError != loggedArtNetError_) {
        io::logEvent(artError ? "Art-Net error: " + art.text : "Art-Net: " + art.text);
        loggedArtNetError_ = artError;
    }
    const auto drops = provider_ != nullptr ? provider_->dropouts() : 0;
    if (drops != loggedDropouts_ && uiMs() - loggedDropoutsMs_ >= 1000) {  // at most once a second, as a count
        io::logEvent("Dropouts: " + juce::String(static_cast<juce::int64>(drops)));
        loggedDropouts_ = drops;
        loggedDropoutsMs_ = uiMs();
    }
}

void ShowSession::alert(AlertKind kind, const juce::String& text) {
    io::logEvent("Alert: " + text);
    std::erase_if(alerts_, [&](const AlertEntry& a) { return a.text == text; });
    alerts_.push_back({kind, text, uiMs()});
}

std::optional<ShowSession::Alert> ShowSession::currentAlert() const {
    const auto now = uiMs();
    std::vector<const AlertEntry*> live;
    for (const auto& a : alerts_)
        if (a.kind == AlertKind::DeviceLost || now - a.ms < kAlertMs) live.push_back(&a);
    if (live.empty()) return std::nullopt;
    // A lost device outranks the rest: nothing plays until it is back.
    const auto lost = std::find_if(live.begin(), live.end(), [](auto* a) { return a->kind == AlertKind::DeviceLost; });
    const AlertEntry& top = lost != live.end() ? **lost : *live.back();
    return Alert{top.kind, top.text, static_cast<int>(live.size()) - 1, top.kind == AlertKind::DeviceLost};
}

void ShowSession::dismissAlert() {
    std::erase_if(alerts_, [](const AlertEntry& a) { return a.kind != AlertKind::DeviceLost; });
}

void ShowSession::setDeviceSettingsOpen(bool open) {
    if (open == settingsOpen_) return;
    settingsOpen_ = open;
    // JUCE changes this XML only for deliberate picks in the selector, so a
    // device lost (and a default opened) while the window is open does not
    // count as a choice. No XML yet (first launch) reads as empty.
    const auto choice = [this] {
        const auto xml = devices_.createStateXml();
        return xml != nullptr ? xml->toString() : juce::String();
    };
    if (open) {
        choiceAtOpen_ = choice();
        return;
    }
    if (choice() == choiceAtOpen_) return;
    adoptDevice();
}

void ShowSession::adoptDevice() {
    const auto setup = devices_.getAudioDeviceSetup();
    if (setup.outputDeviceName.isEmpty()) {
        // JUCE records an explicit pick in its state XML only when it worked,
        // so an empty name there means "none" was chosen; otherwise the pick
        // failed to open and the previous choice stays (and is retried).
        const auto xml = devices_.createStateXml();
        if (xml == nullptr || xml->getStringAttribute("audioOutputDeviceName").isNotEmpty()) return;
        output_->clearDesiredSetup();
        hasDesired_ = false;
    } else {
        output_->setDesiredSetup(setup, devices_.getCurrentAudioDeviceType());
        hasDesired_ = true;
    }
    io::logEvent("Audio device chosen: " + setup.outputDeviceName + " at " + juce::String(setup.sampleRate, 0) + " Hz, buffer " +
                 juce::String(setup.bufferSize));
    settings_.setAudioDeviceState(*stateXml());
}

}  // namespace bigtop::app
