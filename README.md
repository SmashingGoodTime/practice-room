# Practice Room

A practice trainer for voice, guitar, bass, piano and drums. It shows what you played
against the notes of a song, in real time, so you can see *where* you are flat or sharp
rather than just being told that you are. Drums are unpitched, so they are detected by
onset and scored purely on timing.

**[Download it for Windows](https://github.com/SmashingGoodTime/practice-room/releases/latest/download/Practice-Room-Windows.zip)**,
unzip it and open `Practice Room`. There is nothing to install. If Windows says it "protected
your PC", that is only because it has not met the app before: **More info**, then **Run anyway**.

The exercises and the demo song work straight away. **Add song...**, which turns your own music
into charts, also needs the [offline pipeline](#the-offline-pipeline). On Linux,
[build it yourself](#building).

![Practising a major scale: notes scrolling right to left, with the live sung pitch traced over them](docs/demo.gif)

Purple bars are the notes to come, and the bright one at the now-line is the note due right now.
The green trace is the live sung pitch. Once a note has been sung its bar is recoloured by how
close it was, from green through to red. Bottom left reads out cents, clarity and input level.
*(Captured in the Neon theme, with a synthesised voice doing the singing.)*

Two halves:

- **The app** (C++ / JUCE 9) — a **standalone** desktop application. It reads the mic,
  runs a hand-rolled MPM / NSDF pitch detector on a 16 kHz analysis stream, and draws a live
  pitch trace on a note highway. It owns the audio device itself; there is no plugin build
  and nothing here is ever loaded by a host.
- **The offline pipeline** (Python) — pre-analyses a song into a `chart.json` note chart:
  vocal separation, pitch tracking, note segmentation, lyric alignment, syllabification.

Design doc: [`docs/DESIGN.md`](docs/DESIGN.md). It holds the exact numbers — filter corners,
window sizes, thresholds, colours, geometry. Read the sections relevant to your files before
writing code.

**This project's own source is MIT** ([`LICENSE`](LICENSE)). It does **not** ship JUCE — you
clone that yourself and accept its licence directly, which matters more than it sounds like:
see [Licence](#licence) below and [`THIRD-PARTY.md`](THIRD-PARTY.md).

Contributing a dependency? Read [`LICENSING.md`](LICENSING.md) first. The short version: zero
copyleft in the shipped binary, and there is a hard do-not-link list.

---

## Practice controls and edit recovery

Open the **...** menu while a chart is loaded:

- **Playback speed:** 50%, 75%, 90%, 100%, 110%, 125%, or 150%, with pitch preserved.
- **Transpose:** up or down one octave. Audio, guide, note targets, and scoring move together.
- **Count in:** off, 2, 4, or 8 beats before playback and each loop repeat. Uses the song BPM
  (120 BPM when the chart has none), adjusted for playback speed. Recording starts directly
  without a count-in so the recorded file begins at its stated chart position.

Speed/key changes pause playback while audio is prepared in the background. Press Play
when preparation finishes. Existing takes are saved but removed from Listen when the
practice settings change, since they belong to the previous speed/key. The WAV sidecar
records the speed and transposition used. Temporary practice audio is removed when released.

Pausing, seeking, or looping ends an active recording and saves that continuous segment.
Press Rec again for the next segment. Reviewing a take does not rewrite its results or
append duplicate history. A fresh unrecorded attempt never replaces a recording's scores.

Chart editing has **Undo** / **Redo**, **Ctrl+Z**, **Ctrl+Shift+Z** (or **Ctrl+Y**), and
**Ctrl+S**. Text fields retain their own text undo. Edits are also saved as recovery drafts
under the app's `drafts/` folder. Reopening the same source restores a matching draft;
**... > Recover edited chart...** also offers drafts from generated exercises or changed
source files. **Save chart** updates the original file and removes the draft. Entering
Edit restores the original key so practice transposition cannot accidentally become an edit.

`PRACTICE_ROOM_DATA` can point to an absolute directory for portable settings or isolated
tests. Without it, the normal per-user PracticeRoom data directory is used.

The C++ suite now includes transport, recording/review, undo/draft recovery, import
cancellation, and signal-based pitch/time tests:

```sh
cmake -S . -B build-windows -DPR_BUILD_TESTS=ON
cmake --build build-windows --config Release
ctest --test-dir build-windows -C Release --output-on-failure
```

## Milestone status

| | | Status |
|---|---|---|
| **M0** | Validate the premise before writing code | done |
| **M1** | JUCE app: mic in, live pitch out | done |
| **M2** | Offline pipeline v1 → `chart.json` | **working end to end** |
| **M3** | Note highway + full-song practice | **feature-complete** |
| **M3.5** | Stage 0 separation + **Add song...** from any audio file | **working end to end** |
| ~~M4~~ | ~~VST3 target + Ableton sync + calibration~~ | **dropped** — standalone only |
| M5 | Lyrics end to end | **built** — faster-whisper timing + lyrics.txt alignment, lyric strip, word editing |
| **M6** | Scoring, post-take review, take recording | **built** |
| **M6+** | Generated exercises, chart editing, monitor level | **built** |
| **M7** | The printable practice chart — bars, chords, melody, words | **built** |

---

## Building

**Windows 11 and Linux are both built and tested.** macOS is unknown rather than
unsupported — nothing in the code is hostile to it, it simply has not been tried.

The Linux port needed **zero source changes**: there is not a single `_WIN32` or
`windows.h` in `src/` or `tests/`, and JUCE covers the rest. What differs between the two
platforms is entirely in this section — the toolchain, the paths, and on Linux a list of
`-dev` packages.

### One-time

JUCE 9.0.0 must be present as a **plain directory** at `./JUCE` (it is *not* a git submodule,
and it is gitignored). From the repo root:

```
git clone --depth 1 --branch 9.0.0 https://github.com/juce-framework/JUCE.git JUCE
```

**You must also have a juce.com account and have accepted the JUCE 9 EULA** to use the free
Starter tier. An unregistered clone is AGPLv3, and that applies to whatever you build from it
regardless of this project's MIT licence. See [`THIRD-PARTY.md`](THIRD-PARTY.md).

### Configure and build — Windows

The machine this was developed on has no Visual Studio IDE and no standalone CMake on `PATH`,
so the commands below use the CMake bundled with the Build Tools. If you have `cmake` and a
compiler on `PATH` already, plain `cmake` works and you can skip the `vcvars64.bat` step.

Open a plain PowerShell prompt in the repo root, then:

```powershell
# 1. Bring the MSVC toolchain into the environment (this is why we shell out to cmd)
cmd /c '"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" && powershell'

# 2. Configure (Release)
& "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" `
    -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release

# 3. Build everything
& "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" `
    --build build
```

With CMake already on `PATH`, that is just:

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

### Configure and build — Linux

Built and tested on Linux Mint 22.3 (Ubuntu 24.04 base), X11, GCC 13.3. `g++` and `make`
are usually already present; CMake, Ninja and a set of `-dev` headers are not:

```bash
sudo apt install cmake ninja-build libasound2-dev libfreetype-dev libfontconfig1-dev \
    libx11-dev libxext-dev libxrandr-dev libxinerama-dev libxrender-dev \
    libxcomposite-dev libxcursor-dev libxi-dev
```

**That list is deliberately shorter than JUCE's own `docs/Linux Dependencies.md`.** This
project sets `JUCE_WEB_BROWSER=0` and `JUCE_USE_CURL=0`, which drops
`libwebkit2gtk-4.1-dev` (~300 MB) and `libcurl4-openssl-dev`; `JUCE_JACK` defaults to `0`,
so `libjack-jackd2-dev` is out; and `juce_opengl` is never linked, so the mesa/EGL packages
are unnecessary. Pasting JUCE's full command in instead installs a lot this build never
touches.

**The X11 `-dev` packages are needed even though JUCE dlopens X11 at runtime.**
`juce_XSymbols_linux.h` loads `libX11.so.6` and friends through `DynamicLibrary`, but
`juce_gui_basics.h` still `#include`s their headers — so a missing package fails at the
include, long before any link step. Having the runtime `.so`s is not enough.

Then, from the repo root:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Configure prints `Package 'egl' ... not found`, and the same for `gl`, `libcurl` and
`webkit2gtk-4.0`. **That is expected and harmless** — JUCE probes for the optional features
this build compiles out and reports the absence rather than failing on it.

Wayland is untested; the X11 session is what has been run. JUCE 9 is X11-native, so under a
Wayland compositor expect it to go through XWayland.

### Both platforms

Build a single target instead of everything with `--target PracticeRoom_Standalone`
or `--target pr_tests`.

For a Debug build use `-DCMAKE_BUILD_TYPE=Debug` and a separate build directory
(`build-debug`) — Ninja is single-config, so reusing one directory for both forces a full
reconfigure each time.

### Running it

```
build\PracticeRoom_artefacts\Release\Standalone\Practice Room.exe
```

On Linux there is no extension, and the space in the product name needs quoting:

```bash
"./build/PracticeRoom_artefacts/Release/Standalone/Practice Room"
```

On first launch, open **Options → Audio/MIDI Settings** and pick the input device and the
mic channel. The app owns the audio device outright, and the choice is remembered between
runs — on Linux in `~/.config/Practice Room.settings`.

On Linux the device layer is ALSA. Under PipeWire that works through its ALSA compatibility
layer with nothing to configure — the app shows up as a normal capture client
(`PipeWire ALSA [Practice Room]`), so `pactl list source-outputs` is a quick way to confirm
the mic is genuinely open if the level meter looks wrong.

**The toolbar shows only what applies right now.** With a chart loaded it is one row —
`Unload | Exercises... | |< Play Levels | Rec Listen Review | ...` — and the free-sing controls
(**Target**, **Free Sing**) are *gone* rather than greyed out, because a permanently disabled
control is a permanent question about something that is not available at all. **Levels** opens
the monitor and guide sliders; they are the widest controls in the app and the thing you touch
once a session, which is a bad trade for a row of the highway. The **...** menu holds what you
do between takes: **Add song...**, **Edit chart**, **Edit theme...**. Below about 700 px of
window width the transport drops onto a second row rather than clipping.

**Full screen is F11**, and also **...** → **Full screen**. Escape comes back out, and the
footer says so for as long as you are in it — the standalone window is built with a minimise
button and a close button and no maximise box, so without this there was no way to reach it.
It is real full screen rather than a maximise: the title bar goes too, which from three feet
away with an instrument in both hands is two centimetres of highway.

On Linux this needs one thing JUCE does not do. `Desktop::setKioskModeComponent` only *resizes*
the window; most window managers then mark a display-sized undecorated window full screen on
their own, and refuse every resize afterwards — so entering worked and leaving was impossible.
The app therefore asks for `_NET_WM_STATE_FULLSCREEN` itself, in both directions
(`src/app/NativeFullScreen.cpp`, X11 resolved through `dlopen`, nothing linked). Windows and
macOS kiosk mode already do the real thing, and there it compiles to nothing.

### Running the tests

All five runners are registered with CTest, so from the build directory:

```
ctest --output-on-failure
```

(On Windows, `ctest.exe` sits next to `cmake.exe` in the Build Tools; on Linux it comes with
the `cmake` package.) Each runner is also an ordinary console app you can run on its own:

```
build\pr_tests_artefacts\Release\pr_tests.exe
build\pr_chart_tests_artefacts\Release\pr_chart_tests.exe
build\pr_render_tests_artefacts\Release\pr_render_tests.exe
build\pr_backing_tests_artefacts\Release\pr_backing_tests.exe
build\pr_score_tests_artefacts\Release\pr_score_tests.exe
build\pr_instrument_tests_artefacts\Release\pr_instrument_tests.exe
```

```bash
build/pr_tests_artefacts/Release/pr_tests
build/pr_chart_tests_artefacts/Release/pr_chart_tests
build/pr_render_tests_artefacts/Release/pr_render_tests
build/pr_backing_tests_artefacts/Release/pr_backing_tests
build/pr_score_tests_artefacts/Release/pr_score_tests
build/pr_instrument_tests_artefacts/Release/pr_instrument_tests
```

**One check in `pr_render_tests` fails until the Python venv exists** — `import: the
practicechart interpreter is discoverable` walks up from the executable looking for
`.venv/bin/python` (`.venv\Scripts\python.exe` on Windows). A clean clone with no venv
reports 41/42 here, and that is the venv missing, not a broken build. See
[The offline pipeline](#the-offline-pipeline).

`pr_tests` covers the DSP core (12 cases). `pr_chart_tests` covers chart parsing, the
time queries, octave folding, and chart editing round-tripped through the writer
(72 checks) — and it parses the REAL `songs/synth-demo/chart.json`, so a schema drift
between the Python writer and the C++ reader fails there rather than on stage. Build a chart
first or those checks skip. `pr_render_tests` renders components offscreen and counts pixels,
which is the only thing that catches "it computes correctly but you cannot see it". Set
`PR_RENDER_DUMP_DIR` to a directory and it writes every frame it renders there as a PNG —
each theme, the keyboard, the transport strip — which is what to look at when one of its
checks fails, or when a colour is being tuned:

```powershell
$env:PR_RENDER_DUMP_DIR = "$env:TEMP\pr-frames"
build\pr_render_tests_artefacts\Release\pr_render_tests.exe
```

```bash
PR_RENDER_DUMP_DIR=/tmp/pr-frames build/pr_render_tests_artefacts/Release/pr_render_tests
```

`pr_score_tests` covers scoring and exercise generation (81 checks). Two of its cases guard
bugs that would be **invisible while using the app** and would quietly teach you to sing
worse:

- **vibrato is not punished.** Textbook vibrato (5.5 Hz, ±50 cents) is perfectly in tune and
  must score as such. If scoring ever reverts to the instantaneous pitch this fails — and the
  only symptom in the app would be a stingy score you would blame on your own singing.
- **the trailing median does not straddle a note boundary.** A median that is not cleared
  between notes reports a stepwise scale as flat *and* late on every note, which reads
  exactly like a latency bug and would be debugged in completely the wrong place.

`pr_backing_tests` covers the `BackingPlayer` lifecycle. **It is the one test that crashes
rather than fails when it catches its bug** — JUCE's resampler takes an integer divide by
zero if the audio thread pulls it after `releaseResources()`, and a hardware fault cannot be
turned into a failed assertion. Exit code `0xC0000094` from that runner means the guard in
`BackingPlayer::renderInto` has been lost. See DESIGN.md §11.12. It also checks the two
buffers an exercise generates, because *which deck* each sound lands on is a pedagogical
decision that fails silently: put the starting reference pitch on the guide deck and the app
still works, you just lose your starting note the first time you turn the guide off.

`pr_instrument_tests` covers the instrument profiles and the per-instrument exercises
(96 checks). Same reasoning as the two above — a bad profile does not fail loudly, it
produces a chart that looks plausible on the highway and is unusable for its instrument.
It asserts that every profile contains its own default root, that each exercise generates
inside its own instrument's range across the whole transposing climb, that drum charts
carry no pitch reference and label their hits `R`/`L`/`K`/`S`/`H`, that the detector's
search range reaches both the open E string on a bass and the top note of the profile it
belongs to, and that the onset detector fires once per strike rather than once per sample
of ringing tail.

Python side:

```
cd python && ..\.venv\Scripts\python.exe -m pytest tests -q
```

```bash
cd python && ../.venv/bin/python -m pytest tests -q
```

Disable the C++ test targets entirely with `-DPR_BUILD_TESTS=OFF`.

### Adding a song from an audio file (M3.5)

Click **Add song...**, pick any audio file, and wait. The app runs the whole
offline pipeline for you — vocal/instrumental separation, pitch tracking, note
segmentation, lyric transcription — then loads the finished chart.

A progress panel covers the highway with the current stage and an overall
percentage; **Cancel** stops it cleanly at the next stage boundary. (the first ever run
also downloads a 610 MB separation model).

Separation is minutes of GPU work, so it runs out-of-process and cannot stall the
audio callback. Preparing songs is a before-you-play activity, which is why the
button lives in the **...** menu rather than on the transport row.

Video containers (`.mp4`, `.mkv`, …) work too; ffmpeg demuxes them first.

The equivalent from a prompt, which also takes the options the button does not:

```bash
practicechart add-song "D:\music\Mr Brightside.mp3" --lyrics brightside.txt
```

**Pass `--lyrics` whenever you have the text.** It is the single largest quality
difference available in the whole pipeline: known lyrics turn a 20–38% word
error transcription problem into a pure timing problem. Without it the chart
still gets words, but they will be wrong often enough to notice.

### Practicing against a chart (M3)

1. Build a chart for a song — **Add song...**, `add-song`, or `import-stems`.
2. Launch the Standalone, click **Load chart...**, pick `songs/<id>/chart.json`.
   (A song added with **Add song...** loads itself when it finishes.)
3. Press **Play**. The backing track plays, the highway scrolls; sing.

Try it immediately with the bundled demo: `songs/synth-demo/chart.json`.

**Wear headphones.** If you practice on speakers, the mic hears the backing track and the
tracker follows the record instead of you. That is the single most likely cause of
"the pitch detection is broken" that is not actually a bug.

**The clock follows what you hear.** When a backing track is loaded, its playback position
*is* chart time. With no backing track the clock falls back to the audio-stream position —
estimates arrive at a steady 125 Hz even during silence, so the stream is drift-free and is
already the time base those estimates are stamped in. Either way the highway can never drift
against the audio.

The backing mix happens strictly *after* the analysis chain reads the mic, so the backing
track can never leak into the pitch detector.

Two things the highway does deliberately, which can look like bugs:

- **The target bar gets taller when you loosen the tolerance.** Its drawn height *is* the
  full-credit window (2 x `tFullCents`), so "inside the bar" means "full marks", with
  nothing to translate in your head.
- **Singing an octave off still puts the trace on the bar**, with a `-1 8ve` badge.
  Scoring is octave-agnostic, so the display folds the same way. If it did not, a bass
  singing a soprano line would see full marks with the trace nowhere near the bar, and
  would stop trusting the feedback.

Every geometry and colour constant lives in `%APPDATA%\PracticeRoom\theme.json`
(`~/.config/PracticeRoom/theme.json` on Linux) and hot-reloads within 250 ms — no rebuild
needed to tune the look.

#### The piano keyboard down the left, in free sing

One key per semitone, lined up with the lane rows beside it, so a key is always at exactly
the same height as the pitch it names. It shows the note you are aiming at (blue) and where
your voice actually is (the pointer on the right edge, at your **true** pitch — not the
octave-folded one the trace draws).

**Click a key to hear it, and to get a bar to aim at.** The same blue target bar the highway
draws appears across the lane at that note, exactly as tall as the full-credit window — so
"what does that note sound like?" and "did I actually sing it?" are the same click. Clicking
that key again takes the bar away, and the footer says which note is pinned for as long as one
is. Drag down the keys for a glissando; it is the same synthesised piano the exercises use for
their guide tone.

**Scroll the keyboard** to look somewhere else in your voice. The lane follows, so a key and
the row it names never come apart. A scrolled view stays where you put it — it stops
auto-following your voice, which is the point of scrolling — and starts following again the
moment you sing something the scrolled window cannot show you, so it is not possible to scroll
away and lose the trace.

**Free sing only.** Load a chart or an exercise and it goes away: there is a bar to aim at,
the bar carries its own note name, and the gutter names every row — a keyboard as well would
be a third copy of the same answer charging 68 px of the view you are reading.

Its keys are drawn in the theme's own colours rather than photographic white and black, so a
dark theme gets a dark keyboard; a near-white slab would be the brightest thing on screen,
which is not what a reference should be. It is dropped automatically on a window too narrow
to spare the width, and turned off entirely with `"piano": { "showPianoKeyboard": false }` in
`theme.json`.

#### Finding your range, and what it is called

**...** → **Find my singing range...** asks for two notes: the lowest you are comfortable on
and the highest. Hold each one for about three seconds — it takes the *median* of the whole
capture, so one cracked note in the middle of a held tone is discarded rather than averaged
in, and the clarity gate is widened while it listens because a lowest note is the creakiest
singing anyone does all day.

It ends on a **result screen**: the two notes, how much range that is, the voice type your
range most resembles, and a chart of all six types on one pitch axis with your span laid
across them. **...** → **My singing range and voice type** opens it again afterwards.

The voice type is a *range match*, and the screen says so. It is decided on the **middle** of
your range rather than its ends — every canonical range in the table is two octaves wide, so
matching endpoints is degenerate (it has the same score anywhere your range sits inside the
canonical one), and a comfortable range is narrower than a canonical one by an amount that
varies per singer. Where two types are nearly equidistant it names both. Real classification
turns on tessitura, timbre and where your register break sits; range is the one input a
machine can measure and the smallest of the four.

What it *does* is transpose every later warm-up to fit: the starting-note menu is intersected
with your measured range, and an exercise is nudged until the whole of it fits inside your
voice. An unmeasured range constrains nothing at all — a guess would be worse than the
instrument default it replaced. The measurement is stored with your student profile, not with
the install.

#### Moving around the song, and drilling one section

The strip under the lyrics is the whole song: the chart's note density behind a playhead, so
verses, choruses and the gaps between them are visible as shape rather than as a number.

| Gesture / control | What it does |
|---|---|
| Click or drag the strip | Scrub. Playback does **not** stop — drop into the chorus and hear it. |
| `\|<` | Back to the start |
| `<<` | Back 5 seconds (stops at the loop start while a loop is armed) |
| Drag the thin lane along the top | Mark a section to loop |
| Drag a loop edge | Move that end; the other stays put |
| Click the thin lane | Clear the loop — the only destructive gesture in the strip, which is why it is not the one used for seeking |
| **Loop** | Arm/disarm. With no section marked yet it loops the phrase you are in, with half a second of run-up |

Turning **Loop** off keeps the section, so running the whole song and then going back to the
same eight bars does not mean marking them again.

**While a loop is armed the song never ends by itself.** A section ending is not a
performance ending, and popping the review screen up in the middle of the fourth pass at a
bridge would interrupt exactly the thing the loop was armed for. Disarm it, or press
**Review**.

Each pass round the loop starts a new take, for the same reason any other seek does: a score
stitched together from two attempts describes a performance nobody gave.

#### Themes

**...** → **Theme...** picks one of five:

| Preset | Background | For |
|---|---|---|
| **Midnight** | semitone grid | the default — DESIGN.md §7's Okabe-Ito palette |
| **Sheet Music** | treble + bass staff on paper | reading notation while you sing |
| **Staff Dark** | staff over a faint semitone grid | the same, without the white screen |
| **High Contrast** | semitone grid, everything thicker | low vision |
| **Neon** | semitone grid | preference |

The staff presets draw the staff lines **at their true pitch heights** — E-G-B-D-F is
3-4-3-4 semitones, so the spacing is slightly uneven. That is on purpose. Real notation
spaces a staff diatonically, and adopting that here would mean a semitone was worth a
different number of pixels depending on which semitone it was — which would quietly break
the one guarantee the display is built on, that the bar's height *is* the tolerance window.
Every accidental sits exactly where its pitch is instead.

Note names are drawn **inside** the bars as they scroll past, shrinking to stay in the bar
rather than floating above it — a chart spans a whole range and its bars are thin, and a name
sitting above its bar reads as belonging to the note above (`"highway": { "showNoteNames":
false }` to turn them off, `"noteNameShowOctave": false` for `A` rather than `A4`). On a bar
too narrow for the full name the octave digit goes first, and the name itself before it would
ever spill onto the note next door.

**Picking a preset rewrites `theme.json`.** That file is the single source of truth for every
visual constant and is hot-reloaded at 4 Hz, so a preset held only in memory would be
reverted by the next poll. The reverse works too: a `theme.json` containing nothing but
`{ "preset": "Sheet Music" }` is a complete, valid theme — every missing key falls back to
that preset rather than to the defaults.

Only **Midnight** and **Sheet Music** carry the colour-vision guarantee of DESIGN.md §7
(vermilion `#D55E00` against bluish green `#009E73` stays separable under all three common
dichromacies). The others are preferences; the geometry — inside the bar or outside it —
carries the signal in every theme, which is why hue was never allowed to be load-bearing.

**Load chart... opens in your song folder** with no path configured anywhere. It resolves,
in order: the folder you last loaded a chart from, then the repo's own `songs/` directory
found by walking up from the executable, then `%APPDATA%\PracticeRoom\songs`. That mirrors
`_default_library()` in the Python CLI, so the tool that *writes* a song and the app that
*reads* it agree on where songs live without either naming a path. It is remembered in
`%APPDATA%\PracticeRoom\PracticeRoom.settings` — never in serialised session state, because
an absolute path baked into a saved session breaks permanently the day the library moves.

On Linux the song-library fallback is `~/.config/PracticeRoom/songs` — `defaultLibraryRoot()`
asks for `userApplicationDataDirectory`, which JUCE maps to `~/.config`. The resolution
order itself does not change.

The settings file sits beside them, at `~/.config/PracticeRoom/PracticeRoom.settings` —
but **only because `AppSettings` overrides JUCE to put it there.** Left alone,
`PropertiesFile::Options` on Linux ignores `userApplicationDataDirectory` and builds its
path as `~/<folderName>`, which with `folderName = "PracticeRoom"` means a *visible*
`~/PracticeRoom/` in the home directory while `theme.json` and `songs/` live under
`~/.config/PracticeRoom/` — one app, two locations, one of them neither hidden nor
XDG-conformant. So the Linux branch of the constructor derives the path from
`userApplicationDataDirectory` instead. That also honours `XDG_CONFIG_HOME`, which a
hardcoded `.config` would silently get wrong.

**Upgrading moves the old file for you.** A settings file still at
`~/PracticeRoom/PracticeRoom.settings` is migrated on first run, because changing the path
without moving it would silently orphan every stored setting — the app would come up with
defaults and the old file would sit there with nothing pointing at it. The move only ever
goes into an empty slot, so a file already at the new location wins, and the old directory
is removed only when empty. Windows and macOS paths are untouched.

Separately, the standalone wrapper keeps *its* state — the chosen audio device, the mic
channel, window position — in `~/.config/Practice Room.settings` (product name, with the
space). That is JUCE's file, not this project's, which is why the two are named
differently. Delete it to get the first-launch device prompt back.

### Warm-ups: scales, arpeggios and interval drills

Click **Exercises...** and pick one. Ten of them, from long tones to the full twelve-interval
drill, with a starting note, a tempo and a **length** in the same menu. They are *generated as
charts*, so the highway, the lyric strip (solfège syllables), the scoring and the review all
work on a warm-up exactly as they do on a song — and the numbers are comparable between the two.

**It starts by playing you your note.** A piano tone at the first pitch of the exercise rings
on its own, then four count-in clicks, then you sing — which is what a teacher does before
counting you in. That reference is on the *click* deck, not the guide deck, so turning **Guide**
off to test your own ear does not also take away the note you are supposed to start on.

The running guide — one struck piano note per note of the exercise — is on the guide deck, and
**Guide** and its level silence it. Silencing it is the point: a reference you cannot turn off
trains you to follow rather than to pitch. Notes longer than the tone's decay are re-struck
every three beats, as an accompanist would, so a long tone still has something to check against
in the last bar where it is hardest to hold steady.

**Two beats between repetitions.** One beat is not a pause, it is a gap you have to hit: at
72 bpm it is 833 ms to hear how the last pass went, breathe, and be back in position for the
first note of the next one, so the entry gets cracked and the drill teaches the panic instead
of the shape. Rests that are part of a *figure* — the push in the bass octave riff, the gaps
between drum hits — are untouched, and a long tone keeps its own four-beat breath.

**Length is a duration, not a repeat count** — Short (0:45), Medium (1:45) or Long (3:30),
remembered between sessions. One "repeat" means five seconds of a five-note run and the better
part of a minute of the interval drill, so a repeat count would make some exercises trivial and
others interminable; the tempo changes the answer too. Whichever length you pick, an exercise
never does less than one whole pass of itself.

Exercises that transpose walk **up to a turning point and back down** rather than climbing a
semitone per repetition forever, bounded by your range, an octave of climb, and half the
repetitions. Ninety seconds of five-note runs is twenty-odd repetitions, and climbing all of
them would leave the top of the exercise three octaves above where it started. Each repetition
is named after the key it is in (*"Run 9 (F4)"*), so the review's worst-phrase list tells you
where in your range the wheels come off.

The interval drill is the one worth doing regularly — the review groups your errors by the
interval you leapt into, so it ends with something as specific as *"weakest interval:
ascending 6th, −34 cents over 4 attempts"*.

### After the take: recolouring, review, and listening back

- **Notes recolour once they have been sung**, green through vermilion by accuracy, with the
  part you actually sang filled solid — so a note sung well but cut short reads differently
  from one sung badly, and differently again from one never sung (hollow grey). Notes are
  never recoloured *while* they are active: during the note the geometry (trace inside the
  bar) is the signal, and a bar changing colour under the dot would compete with it. Set
  `highway.showScoredNotes` to `false` in `theme.json` to switch it off.
- **Rec** records the mic to `songs/<id>/takes/take-<stamp>.wav` and starts the song. It
  records the same mono sum the detector analysed, before monitoring and the backing track,
  so the take is exactly the signal the score came from. **Listen** plays it back against the
  backing track; scoring is suspended while it does.
- **Review** appears automatically when the song ends. It leads with the one most actionable
  thing — a systematic *"you sat consistently 22 cents flat"* is a single habit to fix, where
  a percentage is a scoreboard — then a cents-error histogram, the weakest phrases worst-first
  (click one to loop it), and the interval breakdown. No score number, no grade, no streak:
  DESIGN.md §6 is explicit that the live view carries none of that, and moving it to the
  review screen would only relocate the gamification.

### Fixing a chart by hand

ASR sits around 30% word error on sung vocals and the note segmenter targets an F-measure of
0.70, so charts come out wrong sometimes. Tick **Edit chart** in the **...** menu, click a note
on the highway, and fix the three things automatic charting actually gets wrong:

- **a wrong word** — retype it, or retype the whole **Line** and press Return to re-flow it
  one word per note across the phrase. That is the fast path: the timing is already right,
  it is only the words that are wrong.
- **a note an octave out** — the dominant segmenter failure, so `-12` / `+12` get their own
  buttons.
- **a note slightly early, late or long** — 10 ms and 25 ms nudges, clamped so notes can
  never be made to overlap.

**Save chart** writes back to `chart.json`, keeping the previous version as `chart.json.bak`.
It re-reads the file and merges, so every field this build does not parse — `$schema`, the
`timing` block, `referenceAudioSha1`, the generator metadata, and the whole contour — survives
untouched. Correcting one word must not silently delete the metadata the offline pipeline
depends on. Editing lyrics also flips `lyricSource` to `manual`, which removes the
"auto-transcribed" badge, because once a human has checked the words leaving it up is its own
kind of lie.

### Taking the chart away from the screen

Every build also writes **`chart.sheet.txt`** next to the chart: a printable practice chart,
the page you put on the music stand and read with the app closed.

```
 0:21  | 9   ·   ·   ·    | 10  ·   ·   ·    | 11  ·   ·   ·    | 12  ·   ·   ·    |
       | G                | Em               | C                | D                |
       |  D3────  F♯3 A3  | ─B3──── A3──G3   | E3───── G3─A3─B3 | ──A3───          |
       |  hold   the line | stead-y     and  | slow    it  down | now              |
```

*(invented words — that is the format, not a real song)*

Four rows to a line of music: bar numbers with a dot per beat, the chord where it changes, the
melody, and the syllable sung on each note. Position across a bar is proportional to **time**,
so a note halfway along a 4/4 bar falls on beat 3, and the dashes are how long a note is held.
The times down the left are positions in the recording, so you can find your place in the
audio. Any row that would be empty is dropped, which turns an instrumental into a plain chord
chart, and a wordless song into notes alone. Note names follow the app — middle C is **C3** —
so the page and the screen never disagree about what you just sang.

**It is deliberately not engraved notation.** Turning a pitch track into note heads and stems
means committing to a quantisation — deciding that a 0.31 s note *is* a dotted quaver — and
being wrong about that on a page somebody is learning from is worse than useless, because
engraved notation reads as authoritative. Time is what the pipeline measured, so time is what
gets drawn.

Bars, key and chords are not in `chart.json` at all: DESIGN.md §3 settled that format on
absolute seconds and the runtime has no use for a bar line. They are measured from
`backing.wav` when the sheet is written — beat tracking, a Krumhansl-Kessler key profile, and
beat-synchronous chroma against chord templates, smoothed with a Viterbi pass and nudged
towards the estimated key — and cached in `cache/harmony.json`. All of it is estimated, the page says so in its own footer, and
[`python/practicechart/harmony.py`](python/practicechart/harmony.py) documents how each estimate
fails. No audio in the folder? The page falls back to two-second cells labelled with timestamps
rather than inventing bar lines nobody detected — a chart is only useful if bar 9 really is
bar 9.

Re-draw it any time, with different options:

```bash
practicechart sheet songs/<songId> --naming nashville --sevenths
```

| Option | Effect |
|---|---|
| `--part bass\|guitar\|piano\|drums` | draw that part's chart instead. A drum part prints hits (`x`), not pitches |
| `--naming letters\|solfege\|nashville` | the app's own three vocabularies: `C♯3`, `di`, or `#1` |
| `--beats-per-bar 3` | **nothing detects the time signature** — 4/4 is assumed, so say so for a waltz |
| `--sevenths` | allow `7` / `m7` / `maj7` labels as well as plain major and minor |
| `--no-chords` / `--no-octaves` | drop the chord row; print `C` rather than `C3` |
| `--width` / `--cols-per-beat` | page width in columns, and how much room one beat gets |
| `--ascii` | no box drawing, for a printer or console that mangles it |
| `--stdout` | print the page instead of writing the file |

`--no-sheet` on `build` and `add-song` skips the stage. It is the only part of a build that
reads the backing track, and it costs ~15 s on a four-minute song (10–15× realtime, CPU).

## Build options

| Option | Default | Effect |
|---|---|---|
| `PR_ENABLE_ASIO` | **OFF** | When ON, sets `JUCE_ASIO=1` and compiles ASIO support into the app. **Do not distribute a binary built with this ON** — see below. |
| `PR_BUILD_TESTS` | ON | Builds the console test runners. |

### About `PR_ENABLE_ASIO`

Turning it **ON** gives the app direct low-latency access to the Apollo Twin X
through its ASIO driver, instead of going through WASAPI. That is a real, audible improvement
for live monitoring, and it is the reason the option exists. The ASIO SDK is bundled with
JUCE 9 (since 8.0.11), so nothing needs to be downloaded — just reconfigure with
`-DPR_ENABLE_ASIO=ON`.

It defaults to **OFF** for two reasons:

1. **The first build on a clean machine must not fail on an SDK problem.** Off by default
   means configure-and-build works immediately, every time.
2. **Licensing.** The ASIO SDK is **GPLv3 or Steinberg-proprietary**. For a personal,
   undistributed tool this never matters — no distribution, no copyleft obligation. But
   **for any closed-source distribution it must stay OFF** (JUCE falls back to WASAPI), or
   you must obtain Steinberg's proprietary ASIO licence. See `LICENSING.md`.

If you enable ASIO, note the startup order that this rig needs: Apollo powered and its
console running *before* the app.

---

## The offline pipeline

Python 3.11 venv at `.venv`, ONNX-only — `swift-f0` needs no `torch`, and **`torch` must not
be added as an M2 dependency**. `ffmpeg` must be on `PATH`.

```powershell
py -3.11 -m venv .venv
.venv\Scripts\Activate.ps1
python -m pip install -e python
```

```bash
sudo apt install ffmpeg          # the only system package the pipeline needs
python3.11 -m venv .venv
.venv/bin/python -m pip install -e python
```

Python 3.12 also satisfies the `>=3.11,<3.13` floor if that is what the distro ships;
3.11 is what has been run. The CLI then lives at `.venv/bin/practicechart` — there is no need
to activate the venv to use it.

**`-v` reporting `cuda unavailable (ValueError); trying next` in the lyrics stage is
expected, not a fault.** faster-whisper asks for CUDA first, but CTranslate2 needs the
cuDNN/cuBLAS libraries that only `torch` ships — and `torch` is deliberately absent from
this venv — so it falls back to CPU, which is the documented path (~9.7x realtime, ~20 s
for a four-minute chart). Installing `nvidia-cudnn-cu12` here to force GPU is exactly the
kind of change DESIGN.md:375 warns against.

### Commands

| | |
|---|---|
| `practicechart add-song <audioFile>` | **everything**: one file in, a playable song folder out |
| `practicechart import-stems <stemDir> <songDir>` | same, from a real multitrack — **better, when you have one** |
| `practicechart separate <songDir>` | stage 0 only: `source.*` → `stems/vocals.wav` + `backing.wav` |
| `practicechart f0 / notes / lyrics <songDir>` | stages 1 / 2 / 3 on their own |
| `practicechart build <songDir>` | stages 0–6 over an existing song folder |
| `practicechart sheet <songDir>` | re-draw the printable `chart.sheet.txt` — see [above](#taking-the-chart-away-from-the-screen) |
| `practicechart inspect <songDir>` | human summary of what came out, with a pitch sparkline |

Every stage caches; `--force` recomputes, `-v` narrates.

### The separation venv (`.venv-separate`)

Stage 0 runs in a **second venv**, reached by subprocess. `audio-separator`
requires `torch >= 2.3`, and torch must not go anywhere near `.venv`: that one is
ONNX-only by design, and installing torch *after* `faster-whisper` is exactly
what produces the `cudnn_ops64_9.dll` failure DESIGN.md:375 warns about.

One-time setup — **audio-separator first, the pinned torch trio LAST**:

```powershell
py -3.11 -m venv .venv-separate
.venv-separate\Scripts\python.exe -m pip install `
    "audio-separator[gpu]==0.44.5"
.venv-separate\Scripts\python.exe -m pip install `
    torch==2.8.0 torchvision==0.23.0 torchaudio==2.8.0 `
    --index-url https://download.pytorch.org/whl/cu126
```

```bash
python3.11 -m venv .venv-separate
.venv-separate/bin/python -m pip install "audio-separator[gpu]==0.44.5"
.venv-separate/bin/python -m pip install \
    torch==2.8.0 torchvision==0.23.0 torchaudio==2.8.0 \
    --index-url https://download.pytorch.org/whl/cu126
```

Run those as **two separate commands**, in that order. This is not theoretical: on a clean
Linux install, step 1 really does pull `torch 2.13.0` + `torchvision 0.28.0`, and step 2
then uninstalls both and puts the pinned cu126 trio in their place. Collapse them into one
`pip install` and you keep whatever pip resolved first.

Three things about that recipe are load-bearing:

- **`cu126`, not the `cu124` in DESIGN.md.** The cu124 index stopped carrying
  torch after 2.6; 2.8.0 is only on cu126 and cu128.
- **The pinned trio goes LAST.** `audio-separator` depends on `onnx2torch`,
  which depends on `torchvision`; any install that runs after torch can let pip
  resolve torchvision to its newest release, which drags in a **CPU-only**
  torch over the CUDA one — silently, with only a dependency warning.
  Separation still works; it just takes 20–40 minutes instead of 2. Installing
  the exact trio from the cu126 index as the final step makes the CUDA build
  the one that sticks. Check with
  `python -c "import torch; print(torch.cuda.is_available())"`.
- **Re-run that final torch install if you ever add packages to this venv**,
  for the same reason.

No NVIDIA GPU? Use `/whl/cpu` and `audio-separator[cpu]`; everything works, just
slowly. Point `PRACTICECHART_SEPARATOR_PYTHON` at a different interpreter to
override discovery, and `PRACTICECHART_SEPARATOR_MODELS` to move the 610 MB model
cache out of `%LOCALAPPDATA%\PracticeRoom\separator-models` — on Linux that cache
defaults to `~/.cache/PracticeRoom/separator-models`.

**Expect this venv to land around 8 GB, not the ~3 GB the `.gitignore` guesses.** Step 1
installs a complete CUDA **13** library set as torch 2.13.0's dependencies; step 2
uninstalls torch itself but pip does not remove orphaned dependencies, so both that set and
the cu126 one it actually uses stay on disk. Harmless — `torch 2.8.0+cu126` binds the
`-cu12` packages by name — and worth leaving alone, since `onnxruntime-gpu` is also present
for audio-separator's ONNX models. Just do not be alarmed by the size.

**An older card may not appear in `torch.cuda.get_arch_list()` and still work.** A GTX
1050 Ti is `sm_61`, which is absent from the cu126 build's list, but CUDA cubins are
forward-compatible within a major version so the `sm_60` code runs on it. Confirm by
running something real — a `matmul` on `device='cuda'` — rather than by reading the arch
list or pip's output.

### Separation quality, measured here

Mixing a known vocal stem back over its own backing track and separating it
again recovers the vocal at **16.9 dB** scale-invariant SDR, and — the number
that actually matters, since this feeds a pitch chart — the pitch track off the
separated stem matches the ground-truth stem to **0.0 cents median, 99.4% of
frames within 50 cents**. Warm separation of a 30 s clip takes 16 s on the
RTX 3080 Ti.

That is good, and it still does not make separation the preferred path. A
**genuine isolated stem** drops downstream word error to 14.19% against 21.08%
for a separated one (DESIGN.md section 4) — the artifacts that survive
separation hurt the lyrics far more than they hurt the pitch. Use
`import-stems` when you have real multitracks; use `add-song` for everything
else.

---

## Repository layout

```
CMakeLists.txt        build configuration for the app + tests
docs/DESIGN.md        the full design document — the source of truth for all numbers
LICENSE               MIT — this project's own source
THIRD-PARTY.md        attribution for everything we depend on, and what you may redistribute
LICENSING.md          licence decisions and the do-not-link list (read before adding a dep)
songs/synth-demo/     the one bundled song — synthesised, no third-party rights
src/                  C++ app source (namespace pr)
  AudioEngine.cpp       audio thread, lock-free queues, monitor + backing mix
  MainComponent.cpp     the UI shell
  app/AppSettings.cpp   PropertiesFile: song library root, remembered folders, monitor level
  app/VoiceType.cpp     the six voice types, and which one a measured range resembles
  app/NativeFullScreen.cpp  the one X11 message JUCE's kiosk mode does not send
  audio/BackingPlayer.cpp  three decks: backing, guide vocal, recorded take
  audio/ReferenceTone.cpp  the struck note a piano key plays, live on the audio thread
  audio/TakeRecorder.cpp   mic -> WAV, lock-free from the audio thread
  chart/Chart.cpp       the parsed chart, plus the narrow hand-editing API
  chart/ChartWriter.cpp save an edited chart without losing unparsed fields
  dsp/AnalysisChain.cpp resample, condition, MPM pitch detection
  exercise/ExerciseLibrary.cpp  scales and interval drills, generated as charts
  exercise/ExerciseAudio.cpp    their metronome click and pitch guide tone
  exercise/ExerciseDiagram.cpp  the exercise as a picture, derived from its own chart
  score/TakeScorer.cpp  per-note scoring off a trailing median, and the take summary
  import/SongImporter.cpp  spawns the offline pipeline, parses its progress
  ui/Theme.cpp          Okabe-Ito colours, fonts, metrics, and the seven presets
  ui/PracticeRoomLookAndFeel.cpp  the toolbar, menus and call-outs, drawn from the theme
  ui/ExerciseDiagramComponent.cpp fretboard / keyboard / contour / sticking
  ui/PitchLaneComponent.cpp   the pitch lane / live trace
  ui/NoteHighwayComponent.cpp the scrolling highway, note names, staff background
  ui/PianoKeyboardComponent.cpp  the reference keyboard down the left edge
  ui/TransportBarComponent.cpp   scrub, note-density minimap, loop region
  ui/ImportOverlayComponent.cpp  the "preparing your song" panel
  ui/ReviewOverlayComponent.cpp  the post-take review screen
  ui/RangeResultOverlayComponent.cpp  the range finder's result screen
  ui/ChartEditPanelComponent.cpp fix a word, a pitch or a timing by hand
tests/test_pitch.cpp  pitch detector tests (pr_tests console app)
tests/test_score.cpp  scoring + exercise generation (pr_score_tests)
tests/test_instruments.cpp  instrument profiles, exercise diagrams, voice types
tests/test_render.cpp       offscreen rendering: highway, themes, diagrams, result screens
JUCE/                 JUCE 9.0.0 clone — gitignored, not a submodule
.venv/                Python 3.11 venv for the offline pipeline — gitignored
.venv-separate/       Python 3.11 venv holding torch + audio-separator — gitignored, ~8 GB
build/                CMake build tree — gitignored
```

---

## Licence

**MIT**, for everything in this repository. See [`LICENSE`](LICENSE).

Three caveats that MIT does not cover, in descending order of how likely they are to catch
you out. [`THIRD-PARTY.md`](THIRD-PARTY.md) has the full detail.

1. **JUCE is not ours to license to you.** It is gitignored, you clone it yourself, and JUCE 9
   is dual-licensed AGPLv3-or-commercial. This project is developed under JUCE's free
   **Starter** tier, which is perpetual and costs nothing but requires a juce.com account and
   acceptance of the EULA. **An unregistered clone is AGPLv3**, and so is anything you build
   from it — our MIT grant does not change that.

2. **Do not distribute a build made with `PR_ENABLE_ASIO=ON`.** The ASIO SDK is GPLv3 or
   Steinberg-proprietary. Off by default, and it stays off in anything released here.

3. **Charts you generate are derivative works of the songs they came from** — the aligned
   lyrics especially. `songs/` is gitignored for that reason. Keep them local. The one
   exception, `songs/synth-demo/`, is synthesised here and carries no third-party rights.

The separation model weights are also not redistributable. They download to
`%LOCALAPPDATA%\PracticeRoom\separator-models` (`~/.cache/PracticeRoom/separator-models` on
Linux), outside the repo, so they cannot be committed by accident.
