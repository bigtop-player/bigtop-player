# Building a show

Work in **Edit** mode. A show is a list of **steps**; one GO runs one step.

## Add, reorder, delete

- Drop files on the list (WAV, AIFF, FLAC, MP3, Ogg; m4a, AAC, Opus and WMA when ffmpeg is installed, see below): they land where the insertion line is, at the show's level for new steps (-6 dB unless Show settings says otherwise, so a step can still be pushed louder). While a file converts its row shows a progress bar and the status bar says "Importing 3 of 10". A row whose import failed or was cut short (the app was closed meanwhile) has a **Retry** button in Edit mode: it converts the file again from the copy the show keeps.
- Drag a row by the grab handle at its left edge (three bars, 48 px wide) to move it. The line shows where it will land; the list scrolls near its edges. Outside the list the line disappears: letting go there changes nothing. Moving rows never changes which step is NEXT.
- Press Delete on the selected row, or "Delete step" in the editor. The audio file stays in the show folder. A step that is playing asks first; its sound plays on, and its running row keeps the name and waveform until it ends.
- **+ Fade** inserts a step with no sound after NEXT.

## Details

Tick **Details** in the coloured mode bar at the top (any mode) to see under each step's name what it does, in smaller grey lines:

- a sound step's first line: the file name, then only what differs from the default: level, fade in, wait (start delay), start–end range, loop, timecode start, Ontime cue. A file that cannot play is shown in red;
- one line per sound the step changes, named by the step that started it ("Opening song → −6.0 dB in 2.0 s", "Announcement fades out in 3.0 s"); kept sounds get no line;
- "everything else fades out in 2.0 s" when the step fades the rest and something would really be left to fade: a sound started earlier in the list, still running (not faded out by an earlier step), and not named by this step. Keeping them gets no line. On the other rows this is worked out from the list, so sounds that end by themselves and GOs out of list order are not taken into account. The NEXT row looks at what really plays now instead: a sound that ended by itself or is already fading out does not count, a sound started out of order does, and with nothing left to fade the line goes away. A step that fades everything else always keeps the room for this line, blank when there is nothing to fade, so a row never changes height and no row moves under your finger while songs end.

A 0 s time reads "immediately". The system remembers the choice; it is not saved in the show. With Details off the list looks as it always did.

![The step list with Details on](../images/step-details.png)

## The step editor

Press **Edit** on a row. While the editor is open it follows the selection: tap another row, or use Up and Down, and the editor shows that step. Drag the panel's left border to make it wider or narrower (double-click the border for the default width); the width is kept. The panel on the right has the step's name and note, level, fade-in, start delay, loop, start and end points (m:ss.d), the timecode start, the Ontime cue (the text in Ontime's Cue column; Edit mode only) and the file trim. A start or end point inside the music gets a 10 ms declick, so it never clicks.

![The step editor](../images/step-editor.png)

**At the loop point** (for a step with Loop ticked) says what each pass does when it reaches its end point: **Cut** goes straight back to the start point, **Fade out and in** fades each pass out before the end and in again after the start, **Crossfade** fades the end out while the next pass's start fades in, so a bed or atmo loops without a dip. The seam lasts the step's fade-in time, at least 10 ms and at most 4 s (and at most half the loop). The first pass keeps its normal fade-in.

## The waveform and markers

Above Start and End the editor shows the file's waveform, the part that plays in blue. While the step plays, a white line shows where it is. Drag the green start handle or the red end handle to set them by eye; the fields follow, with the same checks as typing. **+** and **−** (or a pinch, or Ctrl and the mouse wheel) zoom in down to one second across; drag the waveform to scroll (on a zoomed-in view a drag scrolls and a tap seeks). While the step plays, a tap on the waveform (away from the handles and the marker strip) jumps the sound there on release, with the same snap and no click as the running row's position bar. The pad editor has the same waveform for a pad's range, but a tap there does not seek.

Marker labels never overlap: in the editor a label may take two lines, in the running rows a label that has no room is left out.

**Add marker** puts a marker in the middle of the view. Drag it along the strip at the bottom of the waveform to move it; tap it to rename or delete it. Markers belong to the file, so every step and pad that plays it shows them, also in the running rows during the show. Markers are Edit-mode only.

**Import markers (CSV)...** reads markers from a Reaper region/marker export or from an earlier Onyx export (below) onto the step's file. A marker after a region counts from that region's start, so one song of a DAW project lands on the step that plays it. Markers already there are not added twice.

## The beat grid

With **Beat detection** on (Settings, General; on by default), a file is analysed once in Edit mode: one file at a time, in a separate helper program next to the app (`bigtop-analyze`, ONNX Runtime with the Beat This! model, MIT licence), so the show process never runs it. The editor waveform shows the beats as ticks and the bars as lines, and the running rows show the bar lines. A status line in the waveform says what is going on: "Analysing beats...", "Beats not analysed yet", "No beats found", "Beat analysis failed" (with an **Analyse again** button) or "Beat detection is off". Importing a file again whose length changed analyses it again. Settings says "not available in this build" when the helper is missing.

![The step editor with the beat grid](../images/step-editor.png)

Fix a wrong grid by right-click on a beat (a long press on a touch screen):

- **Bar starts here** makes that beat the first of a bar.
- **Bars of n beats from here** (2 to 7) sets the bar length from that beat on: for 3/4 songs and meter changes.
- **Clear beats to the next bar** removes the beats of a free-time passage.
- **Undo bar changes** goes back to the analysed bars.
- **Analyse again** asks first and drops your bar changes.

The bar starts come from the music: a song with a kick on beat 1 works well, but a plain metronome click track (accented clicks only) gets poor bar starts. Fix those by hand with "Bar starts here". Odd meters (5/4, 7/8) are often wrong too, and the detected bar start can drift: right-click the first real bar start and choose "Bars of n beats from here" with the right number, which sets every bar after it to the end of the song (or to the next bar you set by hand).

**Snap** (Show settings: Off, Beat or Bar; Off by default) moves a dropped start or end handle, a typed start or end, and a seek in a running row or the editor waveform to the nearest beat or bar line. It never moves a stored point, does not snap across a pause of more than 2 s between beats, and a drop that snaps onto the other handle is refused with the usual "Start must be before End".

## Markers for the lighting desk (Onyx)

On the start panel ("Shows..."), **Export markers (Onyx CSV)...** writes one CSV for the whole show. In Onyx, **Import CSV** in the cuelist view makes one timecode cuelist per step that has a timecode start and markers, with one cue per marker: at the step's timecode start plus the marker's distance from the step's start point. Markers outside the step's start and end are left out.

## Changes to running sounds, and fade steps

A step can also change sounds that are already playing: for each, **keep**, **go to level X dB** or **fade out**, each with its own time (0 = immediate, with a 10 ms declick). A **fade step** has no sound of its own and only does this. A change for a sound that is not running is greyed out; Remove deletes it. A step holds up to 16 changes.

![A fade step with changes](../images/fade-step.png)

## Everything else

Sounds the step does not mention follow the step's **everything else** rule: fade out over a time, or keep. A step that starts a sound fades the rest out over 2 s by default; a step with no sound keeps them. A plain playlist therefore needs no setup.

## m4a, AAC, Opus and WMA

Bigtop Player reads WAV, AIFF, FLAC, MP3 and Ogg itself.
For m4a, AAC, Opus and WMA it uses ffmpeg, if it is installed: Bigtop Player does not ship ffmpeg.
On Windows run `winget install ffmpeg` in a terminal, then restart Bigtop Player.
On macOS `brew install ffmpeg`, on Linux the distribution's ffmpeg package.
Bigtop Player finds ffmpeg on the PATH, or set its path in Settings (Browse...).
Quitting while ffmpeg converts a file stops it at once; that file shows Retry at the next start.
ffmpeg is only used while a file imports; the show plays from the converted FLAC, so ffmpeg is never needed during a show.

## Show settings and pads

**Show settings** (Edit mode) holds the default fade time, the level for new steps (-6 dB), "Pause in Show mode" (off by default: Show mode then has no Pause), the Art-Net target and adapter, the timecode frame rate, snap to beat or bar (Off, Beat, Bar), the pad grid size (rows by columns, up to 24 pads) and Ontime (see [Timecode and Art-Net](Timecode-and-Art-Net.md#ontime)). **Show check**, next to Close, lists every problem the show has now (missing or changed files, failed or unfinished imports, the audio device, Art-Net, Ontime), or says All clear. In Edit mode, drop a file on a pad to assign it, or drag a step by its grab handle onto a pad: the pad takes the step's sound, name, start and end (its own level stays), with no new import; turn on "Edit pads" to open a pad's editor (name, level, trim, and start and end points) instead of firing it. Start and end work like a step's: the pad plays only that part of the file (an empty End plays to the file's end); they are set in Edit mode and apply from the next tap. Dropping a new file on a pad clears them: a new sound plays whole. The editor also works while the pad plays: a new name changes only the label, a new level or trim moves the running sound there over 10 ms (no click), and Clear pad fades the sound out exactly as a second tap would, then the pad is empty.

![Show settings](../images/show-settings.png)
