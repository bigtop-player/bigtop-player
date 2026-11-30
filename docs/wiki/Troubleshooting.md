# Troubleshooting

| Problem | What to do |
|---|---|
| A row is red "missing file" | The audio file is gone from the show's `audio` folder (the app checks every 10 s and shows a banner). Put it back: the row turns normal within 10 s. If it was missing when the show opened, restart the app after putting it back, or drop the file again. |
| A row says "file changed" | The file in `audio` has a different size than when the show opened. Press Retry (Edit mode) or drop the file again. |
| A row says "import failed" | The file could not be read. Hover it for the reason; convert it to WAV and drop it again. |
| GO does nothing and a notice says paused | Press Resume first. |
| SHOW does nothing and a notice says "Resume or press Esc first" | Show mode has no Pause, so it is refused while sounds are paused. Press Resume, or Esc to stop them, then SHOW. |
| An MP3 ends too early | Some variable-bit-rate MP3s without a proper header are cut short. Listen to each MP3 ending once; convert to WAV if cut. |
| A short gap after seeking in a long sound | Accepted: a seek into the streamed part can leave tens of milliseconds of silence, no click. |
| GO is late with a show on an external drive | Every GO opens the file; a spun-down drive is slow. Keep shows on the internal disk. |
| Dropped files are missing | Files can only be dropped in Edit mode. If you leave Edit before an import has started, the files are held ("N dropped files wait for Edit mode") and lost if the app quits first; a file dropped on a pad is discarded with a notice. Do not leave Edit mode right after dropping files: wait until "importing..." has started, ideally finished. |
| A failed import shows "missing file" after restart | Failures are remembered only until the app closes. Press Retry on the row, or drop the file again. |
| The Ontime light is red | Ontime did not answer at the host and port in Show settings. Check that Ontime runs and the system is on its network; playback is never affected. |
| The waveform says "Beat analysis failed" | The helper could not read the file or ran out of time (5 minutes per file, or half the length of a file longer than 10 minutes). Press **Analyse again**; if it fails again, set the bars by hand or turn Beat detection off in Settings, General. |
| Beat detection says "not available in this build" | The helper `bigtop-analyze` or its model is missing from the folder `beat-detection` next to the app. Unpack the downloaded zip as it is, with that folder, or see Contributing for building the model. |
| The bars of a song start in the wrong place | A plain click track (accented clicks only) and unusual meters are hard. Right-click a beat: "Bar starts here" or "Bars of n beats from here". |
| Quitting takes a while | A running conversion is stopped at quit (an ffmpeg one within a second); only a WAV, FLAC or MP3 chunk being written is finished first. |
| m4a/AAC files say "ffmpeg not found at ..." | The ffmpeg path in Settings is wrong. Correct it, or empty the field to use the ffmpeg on PATH. |
| A MIDI button does nothing | Settings shows the learned message per control; Show check names a learned control whose device is not connected. Learn it again if the desk sends something else. Pause from MIDI works only where P does. |
| Something odd happened during a show | Settings, General, **Open logs folder**: one log file per day, and a crash report (`bigtop-crash-*.txt` and on Windows a `.dmp`) after a crash. Send them with your report. |
| Art-Net reaches nothing | In Show settings pick the right network adapter instead of Default. |
| "device lost" banner | The sound card was unplugged. Plug it back in; sound resumes within seconds. |

More checks: Show check (in Show settings) lists every problem the show has right now.
