// Importer.cpp: WAV/FLAC/MP3 -> 48 kHz stereo 24-bit FLAC, SHA-256, target names.
#include "bigtop/io/Importer.h"
#include "bigtop/Text.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#include <CDSPResampler.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_cryptography/juce_cryptography.h>

namespace bigtop::io {

namespace {

constexpr double kShowRate = 48000.0;
constexpr int kShowChannels = 2;
constexpr int kShowBits = 24;
// Header values outside this range are junk, and a 1 s chunk of them could
// be a huge allocation.
constexpr double kMinRate = 8000.0, kMaxRate = 768000.0;
// Random bytes can pass as a few MP3 frames (measured: 5 frames, 0.5 s, of a
// 10.9 s estimate); an MP3 ending this early and this short is refused as junk.
constexpr double kMp3MinFractionOfEstimate = 0.25;
constexpr double kMp3MinSecondsIfEarly = 2.0;
// A decoder (minimp3-class and LAME's own) adds this many frames of delay on
// top of the encoder delay stored in the tag.
constexpr int kMp3DecoderDelay = 529;

/// Frames to cut from an MP3's decoded audio, from its LAME-style tag.
struct Mp3Trim {
    int skipStart = 0;  ///< Decoded frames to skip at the start (encoder delay + 529).
    int dropEnd = 0;    ///< Decoded frames to drop at the end (padding - 529, not below 0).
};

/// Reads the encoder delay and padding from the Xing/Info header of the first
/// MP3 frame. Layout (LAME tag spec): the first frame holds, after its 4-byte
/// header and the side info (32 bytes MPEG-1 stereo, 17 MPEG-1 mono or MPEG-2
/// stereo, 9 MPEG-2 mono; +2 if CRC protected), "Xing" or "Info", a 32-bit
/// flags field, then the optional frames (4), bytes (4), TOC (100) and quality
/// (4) fields the flags announce, then the extension: a 9-byte encoder name
/// ("LAME3.99r", ffmpeg writes "Lavc63.1."), 12 bytes of other data, and at
/// byte 21 three bytes holding delay (high 12 bits) and padding (low 12 bits).
/// Returns zeros when there is no such tag (nothing is trimmed then).
Mp3Trim readMp3Trim(const juce::File& file) {
    juce::FileInputStream in(file);
    if (!in.openedOk()) return {};
    // An ID3v2 tag (often with cover art, tens of KB) comes first: read its
    // size, then look at the window starting at the first frame, not the file.
    unsigned char id3[10] = {};
    if (in.read(id3, 10) != 10) return {};
    juce::int64 start = 0;
    if (id3[0] == 'I' && id3[1] == 'D' && id3[2] == '3')
        // syncsafe size + 10-byte header (+10 more if the footer flag is set)
        start = 10 + ((juce::int64{id3[6]} & 0x7f) << 21 | (juce::int64{id3[7]} & 0x7f) << 14 | (juce::int64{id3[8]} & 0x7f) << 7 | (id3[9] & 0x7f))
                + ((id3[5] & 0x10) ? 10 : 0);
    if (!in.setPosition(start)) return {};
    juce::MemoryBlock block(4096);
    block.setSize(static_cast<size_t>(in.read(block.getData(), 4096)));
    const auto* b = static_cast<const unsigned char*>(block.getData());
    const size_t size = block.getSize();
    size_t f = 0;  // start of the first frame; tags may be followed by zero padding
    while (f < size && b[f] == 0) ++f;
    if (f + 4 > size || b[f] != 0xff || (b[f + 1] & 0xe0) != 0xe0) return {};
    if (((b[f + 1] >> 1) & 3) != 1) return {};  // layer bits 01 = Layer III; the tag layout is MP3's
    const bool mpeg1 = ((b[f + 1] >> 3) & 3) == 3, mono = ((b[f + 3] >> 6) & 3) == 3, crc = (b[f + 1] & 1) == 0;
    const size_t tag = f + 4 + (mpeg1 ? (mono ? 17u : 32u) : (mono ? 9u : 17u)) + (crc ? 2u : 0u);
    if (tag + 8 > size || (std::memcmp(b + tag, "Xing", 4) != 0 && std::memcmp(b + tag, "Info", 4) != 0)) return {};
    const unsigned flags = (unsigned{b[tag + 4]} << 24) | (unsigned{b[tag + 5]} << 16) | (unsigned{b[tag + 6]} << 8) | b[tag + 7];
    const size_t ext = tag + 8 + ((flags & 1) ? 4 : 0) + ((flags & 2) ? 4 : 0) + ((flags & 4) ? 100 : 0) + ((flags & 8) ? 4 : 0);
    // Xing without the LAME extension has no encoder name here; accept only
    // the two writers known to use this layout.
    if (ext + 24 > size || (std::memcmp(b + ext, "LAME", 4) != 0 && std::memcmp(b + ext, "Lavc", 4) != 0)) return {};
    const int delay = (b[ext + 21] << 4) | (b[ext + 22] >> 4);
    const int padding = ((b[ext + 22] & 0x0f) << 8) | b[ext + 23];
    return {delay + kMp3DecoderDelay, std::max(0, padding - kMp3DecoderDelay)};
}

}  // namespace

namespace {
// Formats JUCE cannot read; they import only through an installed ffmpeg.
const char* const kFfmpegOnly = "m4a;aac;mp4;opus;wma";
constexpr int kFfmpegTimeoutMs = 120000;
constexpr const char* kCancelled = "cancelled";

// Decodes the first audio stream of source into a float WAV; on failure wav is gone.
ImportResult decodeWithFfmpeg(const juce::File& ffmpeg, const juce::File& source, const juce::File& wav,
                              const std::atomic<bool>* cancel) {
    const auto name = source.getFileName().toStdString();
    juce::ChildProcess p;
    // stderr is read only once ffmpeg ends: -v fatal keeps it to a line or two even for a file
    // with many damaged frames, so the pipe never fills and stalls ffmpeg until the timeout.
    const juce::StringArray args{ffmpeg.getFullPathName(), "-nostdin", "-v", "fatal", "-y", "-i", source.getFullPathName(),
                                 "-vn", "-map", "0:a:0", "-c:a", "pcm_f32le", "-f", "wav", wav.getFullPathName()};
    if (!p.start(args, juce::ChildProcess::wantStdErr)) return {false, msg("Cannot start %1", {ffmpeg.getFullPathName().toStdString()})};
    // Short waits, so quitting the app (cancel) stops ffmpeg at once instead of after the timeout.
    const auto started = juce::Time::getMillisecondCounter();
    bool finished = false, cancelled = false;
    for (;;) {
        finished = p.waitForProcessToFinish(100);
        if (finished) break;
        if (cancel != nullptr && cancel->load()) { cancelled = true; break; }
        if (juce::Time::getMillisecondCounter() - started >= static_cast<juce::uint32>(kFfmpegTimeoutMs)) break;
    }
    if (!finished) {
        p.kill();
        p.waitForProcessToFinish(5000);  // Windows lets go of the half-written WAV only once ffmpeg is gone
        wav.deleteFile();
        return {false, cancelled ? std::string(kCancelled) : msg("ffmpeg took longer than 2 minutes for %1", {name})};
    }
    const auto err = p.readAllProcessOutput().trim().upToFirstOccurrenceOf("\n", false, false).trim();
    if (p.getExitCode() != 0 || !wav.existsAsFile()) {
        wav.deleteFile();
        return {false, err.isNotEmpty() ? msg("ffmpeg cannot read %1: %2", {name, err.toStdString()}) : msg("ffmpeg cannot read %1", {name})};
    }
    return {true, {}};
}
}  // namespace

bool isImportable(const juce::File& file) {
    return file.hasFileExtension("wav;aif;aiff;flac;mp3;ogg") || file.hasFileExtension(kFfmpegOnly);
}

bool isFfmpegFile(const juce::String& path) {
    return juce::File::isAbsolutePath(path) && juce::File(path).existsAsFile();  // juce::File asserts on a relative path
}

juce::File findFfmpeg(const juce::String& pathEnv) {
#if JUCE_WINDOWS
    const juce::String sep = ";", exe = "ffmpeg.exe";
#else
    const juce::String sep = ":", exe = "ffmpeg";
#endif
    for (const auto& entry : juce::StringArray::fromTokens(pathEnv, sep, "\"")) {
        const auto dir = entry.trim().unquoted();
        if (dir.isEmpty() || !juce::File::isAbsolutePath(dir)) continue;
        const auto f = juce::File(dir).getChildFile(exe);
        if (f.existsAsFile()) return f;
    }
    return {};
}

juce::String ffmpegSearchPath() {
    auto path = juce::SystemStats::getEnvironmentVariable("PATH", {});
#if JUCE_MAC
    path += ":/opt/homebrew/bin:/usr/local/bin";  // Homebrew's folders: an app started from Finder gets a short PATH
#endif
    return path;
}

std::string hashFile(const juce::File& file) {
    juce::FileInputStream in(file);
    if (!file.existsAsFile() || !in.openedOk()) return {};
    const juce::SHA256 sha(in);
    // SHA256 stops quietly at a read error; a hash of part of the file would
    // wrongly match or miss other files.
    if (in.getStatus().failed() || in.getPosition() != file.getSize()) return {};
    return sha.toHexString().toStdString();
}

juce::File chooseAudioTarget(const juce::File& audioDir, const juce::String& stem, const Show& show) {
    const auto showDir = audioDir.getParentDirectory();
    const auto taken = [&](const juce::File& f) {
        if (f.exists()) return true;
        return std::any_of(show.files.begin(), show.files.end(), [&](const AudioFile& a) {
            return showDir.getChildFile(juce::String::fromUTF8(a.path.c_str())).getFullPathName().equalsIgnoreCase(f.getFullPathName());
        });
    };
    for (int n = 1;; ++n) {
        const auto f = audioDir.getChildFile(n == 1 ? stem + ".flac" : stem + " (" + juce::String(n) + ").flac");
        if (!taken(f)) return f;
    }
}

// viaFfmpeg: may hand a file JUCE cannot read to ffmpeg (false for ffmpeg's own WAV, so it never loops).
// searchPath: the folders to find ffmpeg in.
static ImportResult convertImpl(const juce::File& source, const juce::File& target, const std::function<void(float)>& progress,
                                bool viaFfmpeg, const ImportOptions& options) {
    const auto tmp = target.withFileExtension(".flac.tmp");
    std::unique_ptr<juce::OutputStream> out;
    std::unique_ptr<juce::AudioFormatWriter> writer;
    // Every failure path goes through here so no partial file survives; the
    // file is closed first because Windows cannot delete an open file.
    const auto fail = [&](std::string why) {
        writer.reset();
        out.reset();
        tmp.deleteFile();
        return ImportResult{false, std::move(why)};
    };

    // moveFileTo would silently replace it; chooseAudioTarget never picks one.
    if (target.exists()) return ImportResult{false, msg("The target already exists: %1", {target.getFullPathName().toStdString()})};

    juce::AudioFormatManager formats;  // the only formats the owner may drop
    formats.registerFormat(new juce::WavAudioFormat, true);
    formats.registerFormat(new juce::FlacAudioFormat, false);
    formats.registerFormat(new juce::MP3AudioFormat, false);
    formats.registerFormat(new juce::AiffAudioFormat, false);
    formats.registerFormat(new juce::OggVorbisAudioFormat, false);
    const std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(source));
    // Also a file whose name lies about its format (Opus named .ogg, AAC named .mp3), if ffmpeg is there.
    if (reader == nullptr && viaFfmpeg && source.existsAsFile()) {
        // A path set in Settings is meant: never fall back to PATH, say what is wrong with it.
        if (options.ffmpegPath.isNotEmpty() && !isFfmpegFile(options.ffmpegPath))
            return fail(msg("ffmpeg not found at %1", {options.ffmpegPath.toStdString()}));
        const auto ffmpeg = options.ffmpegPath.isNotEmpty()
                                ? juce::File(options.ffmpegPath)
                                : findFfmpeg(options.ffmpegFolders ? *options.ffmpegFolders : ffmpegSearchPath());
        if (ffmpeg == juce::File() && source.hasFileExtension(kFfmpegOnly))
            return fail(msg("Cannot read %1: install ffmpeg to import this format", {source.getFileName().toStdString()}));
        if (ffmpeg != juce::File()) {
            // Ends in .wav: JUCE picks a reader by extension.
            const auto wav = target.withFileExtension(".ffmpeg.tmp.wav");
            auto r = decodeWithFfmpeg(ffmpeg, source, wav, options.cancel);
            if (r.ok) {
                r = convertImpl(wav, target, progress, false, options);
                // The user dropped the source, not ffmpeg's WAV: name that one.
                r.error = juce::String(r.error).replace(wav.getFileName(), source.getFileName()).toStdString();
            }
            wav.deleteFile();
            return r;
        }
    }
    if (reader == nullptr)
        return fail(msg("Not a readable WAV, AIFF, FLAC, MP3 or Ogg file: %1", {source.getFileName().toStdString()}));
    const double rate = reader->sampleRate;
    // Shrinks when an MP3 ends before JUCE's length estimate (see readMp3 below).
    juce::int64 inLen = reader->lengthInSamples;
    const bool isMp3 = reader->getFormatName() == juce::MP3AudioFormat().getFormatName();
    // Gapless: reads start `startOffset` frames into the decoded audio and the
    // padding at the end is left unread. If the trim would eat everything the
    // tag is not believable, so the file is imported untrimmed.
    juce::int64 startOffset = 0;
    if (isMp3) {
        const auto trim = readMp3Trim(source);
        if (inLen > static_cast<juce::int64>(trim.skipStart) + trim.dropEnd) {
            startOffset = trim.skipStart;
            inLen -= startOffset + trim.dropEnd;
        }
    }
    const juce::int64 estimatedLen = inLen;
    if (inLen <= 0 || reader->numChannels == 0 || !(rate >= kMinRate && rate <= kMaxRate))
        return fail(msg("The file contains no usable audio: %1", {source.getFileName().toStdString()}));

    auto stream = std::make_unique<juce::FileOutputStream>(tmp);
    if (stream->failedToOpen()) return fail(msg("Cannot write %1", {tmp.getFullPathName().toStdString()}));
    stream->setPosition(0);
    stream->truncate();  // a leftover tmp of a crashed import must not leak into this one
    out = std::move(stream);
    writer = juce::FlacAudioFormat().createWriterFor(
        out, juce::AudioFormatWriterOptions{}.withSampleRate(kShowRate).withNumChannels(kShowChannels).withBitsPerSample(kShowBits));
    if (writer == nullptr) return fail(msg("Cannot create the FLAC encoder"));

    const bool resample = rate != kShowRate;
    const int chunk = static_cast<int>(rate);  // 1 s of input
    const int inCh = static_cast<int>(std::min<unsigned>(reader->numChannels, kShowChannels));
    // Same duration as the source: r8brain's output is latency-compensated,
    // so after flushing exactly this many frames it is time-aligned.
    const auto outLen = [&] { return resample ? std::llround(static_cast<double>(inLen) * kShowRate / rate) : inLen; };

    std::vector<std::unique_ptr<r8b::CDSPResampler24>> resamplers;
    if (resample)
        for (int ch = 0; ch < inCh; ++ch) resamplers.push_back(std::make_unique<r8b::CDSPResampler24>(rate, kShowRate, chunk));
    const int maxOut = resample ? resamplers[0]->getMaxOutLen(chunk) : chunk;

    juce::AudioBuffer<float> in(inCh, chunk), outBuf(kShowChannels, maxOut);
    std::vector<double> dbl(static_cast<size_t>(chunk));
    juce::int64 readPos = 0, written = 0;
    // Bounds the zero-feeding flush; r8brain's latency is far below 10 s.
    int flushChunks = 0;

    // Reads n frames of an MP3 one MP3 frame (1152) at a time and returns how
    // many decoded. JUCE's MP3 length is an estimate, so reading past the
    // real end is normal and must not refuse a playable file; the piece in
    // which the end falls is dropped (at most 26 ms), since JUCE does not
    // say how much of it was real audio and how much its zero fill.
    // shortcut: JUCE estimates MP3 length from the first frame when there is no Xing/Info tag, so a header-less VBR file whose estimate is too short imports with its ending cut, and a tag-less VBR clip under 2 s whose estimate is far too long is refused as junk; upgrade to a decoder with exact VBR length if rehearsal shows it
    const auto readMp3 = [&](int n) {
        int got = 0;
        while (got < n) {
            const int piece = std::min(1152, n - got);
            float* dest[kShowChannels] = {};
            for (int ch = 0; ch < inCh; ++ch) dest[ch] = in.getWritePointer(ch, got);
            if (!reader->read(dest, inCh, startOffset + readPos + got, piece)) break;
            got += piece;
        }
        return got;
    };

    juce::uint32 lastReportMs = juce::Time::getMillisecondCounter();
    while (written < outLen()) {
        if (options.cancel != nullptr && options.cancel->load()) return fail(kCancelled);
        int n = static_cast<int>(std::min<juce::int64>(chunk, inLen - readPos));
        if (n > 0) {
            if (isMp3) {
                const int got = readMp3(n);
                if (got < n) {
                    inLen = readPos + got;  // the real end
                    const bool junk = inLen == 0
                        || (static_cast<double>(inLen) < kMp3MinFractionOfEstimate * static_cast<double>(estimatedLen)
                            && static_cast<double>(inLen) < kMp3MinSecondsIfEarly * rate);
                    if (junk) return fail(msg("Nothing in the file decodes as audio: %1", {source.getFileName().toStdString()}));
                }
                n = got;
            } else if (!reader->read(in.getArrayOfWritePointers(), inCh, readPos, n)) {
                // A WAV read error means a damaged file; importing the zeros
                // JUCE fills in would silently replace music with silence.
                return fail(msg("The file is damaged or cut short: %1", {source.getFileName().toStdString()}));
            }
            readPos += n;
            if (written >= outLen()) break;  // an MP3 that ended exactly where the last chunk did
        }
        if (n == 0 && (!resample || ++flushChunks > 10)) {
            return fail(msg("Internal error: resampler did not produce the expected length"));
        }

        int produced = n;
        if (resample) {
            const int len = n > 0 ? n : chunk;  // past the end: feed silence to flush the filter tail
            for (int ch = 0; ch < inCh; ++ch) {
                if (n > 0) std::copy(in.getReadPointer(ch), in.getReadPointer(ch) + n, dbl.begin());
                else std::fill(dbl.begin(), dbl.end(), 0.0);
                double* op = nullptr;
                // Same input lengths into identical resamplers give the same output length.
                produced = resamplers[static_cast<size_t>(ch)]->process(dbl.data(), len, op);
                std::transform(op, op + produced, outBuf.getWritePointer(ch), [](double v) { return static_cast<float>(v); });
            }
        } else {
            for (int ch = 0; ch < inCh; ++ch) outBuf.copyFrom(ch, 0, in, ch, 0, n);
        }
        if (inCh == 1) outBuf.copyFrom(1, 0, outBuf, 0, 0, produced);  // mono plays on both sides

        const int toWrite = static_cast<int>(std::min<juce::int64>(produced, outLen() - written));
        if (toWrite > 0 && !writer->writeFromAudioSampleBuffer(outBuf, 0, toWrite))
            return fail(msg("Cannot write %1 (disk full?)", {tmp.getFullPathName().toStdString()}));
        written += toWrite;
        // At most every 100 ms: the UI only needs to see it move.
        if (progress && juce::Time::getMillisecondCounter() - lastReportMs >= 100) {
            lastReportMs = juce::Time::getMillisecondCounter();
            progress(static_cast<float>(static_cast<double>(written) / static_cast<double>(std::max<juce::int64>(outLen(), 1))));
        }
    }

    writer.reset();  // finishes the FLAC stream (header with length) and closes the file
    out.reset();
    // JUCE cannot report errors on close (e.g. disk full at the end), so the
    // finished file is read back before it gets the real name.
    {
        const std::unique_ptr<juce::AudioFormatReader> check(juce::FlacAudioFormat().createReaderFor(new juce::FileInputStream(tmp), true));
        if (check == nullptr || check->lengthInSamples != written || check->sampleRate != kShowRate || check->numChannels != kShowChannels)
            return fail(msg("The written file did not read back correctly (disk full?): %1", {tmp.getFullPathName().toStdString()}));
    }
    if (!tmp.moveFileTo(target)) return fail(msg("Cannot rename to %1", {target.getFullPathName().toStdString()}));
    if (progress) progress(1.0f);
    return {true, {}};
}

ImportResult convertToShowAudio(const juce::File& source, const juce::File& target, const std::function<void(float)>& progress,
                                const ImportOptions& options) {
    return convertImpl(source, target, progress, true, options);
}

}  // namespace bigtop::io
