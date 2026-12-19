# Biltroy Scope measurement reference

What each part of Scope's window shows and how each tab measures it, in more detail than the
[manual](https://www.biltroyaudio.com/scope/manual) gives. The manual is the place to start for
installing Scope, setting it up and reading a tab; this page is for checking exactly what a
number means, and for anyone working on the measurement code.

In this page, **Pre** is the Scope before the plugin you're measuring and **Post** the Scope after
it.

## Contents

- [The window](#the-window)
- [Live Analysis Tabs](#live-analysis-tabs): [Tone](#tone-tab) · [Dynamics](#dynamics-tab) · [Waveform](#waveform-tab) · [Stereo](#stereo-tab) · [Null](#null-tab)
- [Measurement Tabs](#measurement-tabs): [Harmonics](#harmonics-tab) · [EQ Curve](#eq-curve-tab) · [Compression](#compression-tab) · [Attack / Release](#attack--release-tab) · [Plugin Delay](#plugin-delay) · [Distortion](#distortion-tab)
- [Test Signal Controls](#test-signal-controls)
- [Tips and Best Practices](#tips-and-best-practices)
- [Known Limits](#known-limits)

---

## The window

The window opens at **1280 × 800** and resizes freely (down to 960 × 600). It has three parts:

- **The headline (top).** Every tab states the question it answers, then what it found, in plain words, with the one number that answers it shown large at the right. For example, on Compression: *TEST · How hard does it squash loud sounds?* → **Starts compressing near −20 dB** · *ratio about 4.0:1* → **RATIO 4.0 :1**. On Stereo: **Wider by 4.2 dB** · *safe in mono*. The headline turns **amber** when it's something worth acting on (clipping, mono cancellation).
- **The graph (middle).** The tab's view, taking most of the window.
- **The dock (bottom).** All **ten tabs** as icons, grouped by how they get their signal:
  - **LISTEN** (your program material): **Tone · Dynamics · Waveform · Stereo · Null**
  - **TEST** (injects a test signal): **Harmonics · EQ Curve · Compression · Attack / Release · Distortion**

  On a TEST tab the test signal's controls sit at the dock's right end ([Test Signal Controls](#test-signal-controls)). Hover a tab for its question as a tooltip.

**Colors.** *Into your plugin* (Pre) is always **gray** — it's the reference. *Out of your plugin* (Post) is always **cyan** — it's what you're judging, so it's the one color that stands out. **Amber** means Scope is replacing your audio: a test signal or the Null tab's difference. A calmer light frame means you're comparing [Before / After](#before--after).

**Settings pill.** Tone, Dynamics and Stereo keep their settings behind one pill at the graph's top right, which shows the current settings at a glance (*History: 12 s*, *Smoothing: Medium · Long-term average: On*). Click it for the choices, each with a one-line explanation, and **Start over** to clear the readings. The other tabs put their few controls in a row above the graph.

Graph titles follow the same rule: the plain name first, the engineering term after it — **OUTPUT LEVEL vs INPUT LEVEL · transfer curve**, **MONO SAFETY · correlation**, **STEREO FIELD · goniometer**.

The top-right **ⓘ** icon opens an **About** box (version, plugin format, OS, and a link to the [manual](https://www.biltroyaudio.com/scope/manual)).

### Analysis Channel

The top-right **`L+R · L · R · Side`** selector that picks which signal *all* analysis runs on:

| Mode | Signal | What it is | Test signals play |
|---|---|---|---|
| **L+R** (default) | (L + R) / 2 | both channels combined — the whole signal (a.k.a. Mid / Mono) | on both channels, in phase |
| **L** | L | the left channel only | on the left only |
| **R** | R | the right channel only | on the right only |
| **Side** | (L − R) / 2 | the stereo difference — what lives only in the sides | anti-phase (L = −R), so all side and no mid |

Your audio always passes through untouched in full stereo. The test signals follow the selector, so every test tab measures what you are looking at: switch to **Side** to measure what a plugin does to the sides (an M/S EQ's side band, a widener's added top-end) on *any* tab — spectrum, compression curve, distortion, and so on. On a mono track every test signal plays on the one channel. The selector is grayed out on **Stereo** (which uses both channels) and on a two-curve **EQ Curve**.

### Before / After

**Before | After** in the title bar, beside the analysis channel, compares everything between the two Scopes, from any tab: one plugin, or a whole chain if there's more than one plugin between them. **Before** plays the audio as it enters the first Scope, lined up for the delay of everything after it: everything between the Scopes bypassed. **After** plays what reaches the second Scope. The lit side is what you hear. With neither lit the comparison is off, and clicking the lit side turns it off.

While you compare, the line above the headline says so and what you hear, for example *Comparing · Hearing before: everything between the Scopes bypassed · at the same loudness as after*. A light frame around the window shows whenever the comparison changes what you hear: Before, or After turned down to match. After at its own level is your plain output, so it has no frame.

Louder usually sounds better, so **Match** (off until you turn it on, saved with the project) turns the louder side down to the other's short-term loudness, and you compare the sound, not the level. Beside it, the match shows how much louder After is (**+2.1 dB**), or **measuring…** until both sides have played for about 3 seconds. With Match on, until then Before is silent rather than unmatched, which could be much louder. If your plugin's level changes a lot (a trim pulled down, a mute), the match is measured again and the headline says so. With Match off, each side plays at its own level.

The comparison never plays in an offline render, and the Null tab's **Solo difference** takes over while it plays. It stops when you close the window or load a project, and only Match is saved.

### Measurement Safety

The measurement tabs replace your audio with a test signal — dangerous on a master bus. Scope makes this impossible to miss:

- An **amber border** frames the whole window and the question line above the headline turns **amber** ("Test signal playing · your audio is replaced…") whenever any stimulus is active. The same goes for the Null tab's difference. [Before / After](#before--after) is a comparison you chose, not a hazard, so it has its own calmer frame.
- The dock's **Measure** button turns solid amber while a test signal plays.
- The stimulus **auto-stops** when you **stop DAW playback**, and when you **leave for a tab that doesn't use it**, so a tone can't keep blasting after you stop the transport. The Harmonics sine (and its aliasing scan) is the one exception: it keeps playing on Tone and Dynamics, so you can watch the tone there. The two-tone IMD test and Waveform's test waves stop when you leave their tab.

Throughout, the color language is consistent: **gray = into your plugin**, **cyan = out of your plugin and your current selection**, **amber = act on this**: a test signal or the difference replacing your audio, or a result worth fixing (clipping, mono cancellation). Nothing decorative is amber.

### Cursor Readouts, Zoom & Stored Curves

- **Cursor readout:** hover any measurement plot for a hairline, a dot on the curve, and a value chip reading the exact value at that point (frequency + level/phase/delay, input→output level, time→gain-reduction, or frequency→THD%). **Click to lock** it; click again or move off to release.
- **Zoom:** drag a rectangle over a plot to zoom to it (a flat one zooms frequency or time alone), or turn the mouse wheel over the plot (both axes, about the pointer) or over an axis's labels (that axis alone). **Double-click** goes back to the full range. Zoom never goes past the plot's own range, readouts and locked cursors read true values while zoomed, and plots that sit side by side keep their shared axis together (EQ Curve's two panels, Compression's two plots, Stereo's two lanes). Harmonics zooms its level only, and says it's zoomed in the corner of the well; Stereo zooms its frequency only. Harmonics and IMD zoom their level no narrower than 10 dB. The Dynamics tab's live meters scale themselves and don't zoom.
- **Keep a curve (A/B):** the TEST tabs (EQ Curve, Compression, Attack/Rel, Distortion, and Harmonics with a sine) have **+ Store curve**, which keeps the current measurement, drawn dashed under the live one. Each tab holds up to four, each with its own dash pattern and a name in the legend; **Stored N** beside it renames or clears them. Drop in plugin A, store it, swap to plugin B, and compare directly. An EQ curve stored as L/R or Mid/Side shows when that mode is chosen again.

### Snapshot: PNG, Clipboard and CSV

The camera button in the title bar works the same on every tab:

- **Save PNG** saves the graph at twice the window's size.
- **Copy image** puts the graph on the clipboard, ready to paste into a chat or a document.
- **Export CSV** saves the numbers behind the graph, for example the frequency with each curve's level change and phase on EQ Curve, each harmonic's level on Harmonics, or the samples into and out of the plugin on Waveform. Stored curves come along as extra columns.

The file name holds the tab's name and the time.

### Plugin CPU

At the right of the row under the headline, on every tab, Scope shows how long your plugin takes per buffer, as a share of the time each buffer has (its length over the sample rate): **typical** (the median) and **worst** (the 99th percentile) over the last 1024 buffers, and the **peak** since you last pressed **Reset**. It is the time from the end of the Scope before your plugin to the start of the Scope after it, so it only works when your host runs the two Scopes and your plugin one after another on one thread, in the same audio cycle. Where Scope can't confirm that (your host runs the chain in parallel, the two Scopes run in separate processes or sit on different tracks, or your host's timing can't confirm the order), the readout and its Reset don't show at all. They come back with numbers as soon as your host runs the chain in order.

What it counts: anything else your host runs between the two Scopes counts too (other plugins between them, other tracks if the Scopes sit on different tracks, and a little of the host's own work), and work your plugin does on its own background threads isn't counted. The peak includes any moment the host's thread was held up.

### Saved With Your Project

Scope remembers how you left it. Save the project, reopen it, and the Scope after your plugin comes back on the same tab with the same analysis channel, test-tone frequency and level, view options (smoothing, history, zoom), EQ Curve mode and resolution, window size, and every tab's **stored** curves, names and all (a project from an older version brings its one frozen curve in as the first). Test signals are never restored: a reopened project always starts with your own audio, and you press Measure again yourself.

### Your Own Defaults and Colors

Set Scope up the way you like it (tab, analysis channel, test-tone frequency and level, view options, window size), then open **About and settings** (the info button, top right) and press **Save as default**. Every new Scope opens that way; a project you reopen still comes back as you saved it, and stored curves stay with their project. **Reset to factory** forgets your defaults.

The same window offers **Color-blind safe** curve colors, chosen so Pre, Post and their averages stay apart with protanopia and deuteranopia. The choice applies at once to every open Scope window (in a host that runs each plugin in a process of its own, the others take it up when you open their About), and is kept for every project after.

Both are kept in one small file of your own:

| System  | File |
|---------|------|
| Windows | `%APPDATA%\Biltroy Audio\Biltroy Scope.settings` |
| macOS   | `~/Library/Application Support/Biltroy Audio/Biltroy Scope.settings` |
| Linux   | `~/.config/Biltroy Audio/Biltroy Scope.settings` |

Deleting it is the same as Reset to factory plus the standard colors. A damaged file is ignored.

---

## Live Analysis Tabs

### Tone Tab

Real-time FFT frequency analysis showing how the plugin is shaping your audio's frequency content.

**What you see:**
- **Pre signal** (gray, dimmed) — the unprocessed spectrum
- **Post signal** (cyan) — the processed spectrum
- **Pre / Post Averages** — 10-second rolling averages, with a faint fill between them showing the cumulative EQ difference

**Settings pill (top right):** smoothing speed (**Fast / Medium / Slow**), the **long-term average** lines on or off, and **Start over**, which clears the rolling averages and the fluctuation markers so the averaged Pre↔Post comparison reflects only post-tweak audio — the "start over after a plugin change" companion to the same control on the Dynamics tab.

**Interactive inspection:** hover for a hairline + tooltip (frequency, Pre dB, Post dB); click to lock, click again to unlock. Beside Post, a pill gives the change in dB where both sides stand clear of the -90 dB floor, or says **added by your plugin** or **removed by your plugin** where only one does. A side counts once it is 6 dB over the floor and stays counted until it falls within 3 dB of it; with the hairline still, it changes only once half a second running says so, so a level wavering at the floor doesn't make the pill flicker. A side whose row reads `---` never gets a figure against it: it counts as gone at once.

**Frequency Variance Markers:** after ~3 seconds, up to **5 floating markers** highlight where the Pre and Post *average* curves diverge most — i.e. where the plugin is making its biggest EQ changes over time. Clustered markers indicate a broad shelf/resonance; a `↑` boost marker indicates a frequency synthesized or heavily boosted from near-silence. Markers are based on the rolling 10-second averages, so let audio run 10+ seconds for accurate positions.

**Axis:** X = 20 Hz–20 kHz (log), Y = −90 dB to +12 dB.

---

### Dynamics Tab

Reveals how the plugin is affecting dynamic range and level in real time.

**Waveform comparison (top):** Pre (gray, background) vs Post (cyan, foreground) overlaid; where Post is smaller than Pre, compression/limiting is occurring, highlighted by the cyan fill. History (settings pill): **6 s** or **12 s** (default).

**Start over (settings pill):** clears all readings and history — waveform, the 30 s rolling average, GR history, and the In/Out levels — so measurement starts over after you tweak the plugin chain. The auto-zoom is kept so the view doesn't jump.

**Average cut** — gain reduction averaged over the last 30 s — is the big number in the headline. **Chips** along the bottom of the waveform carry the rest:

| Chip | Description |
|---|---|
| **Cut now** | Instantaneous gain reduction — holds the last non-zero value |
| **Loudness in / out** | RMS input / output level (dB) |
| **Change** | Net level difference (cyan when the level changed, gray = unity) |

> **Double-click** the chips for the same full reset as **Start over**.

> **Auto-restart:** when the amount of cut changes for good — a plugin switched off or on, a big setting change — the readings restart by themselves instead of taking half a minute to forget the old state. It triggers when the last ~0.5 s differs from the 30 s average by more than 1.5 dB (or 40% of the average cut, whichever is larger) for 3 s of playback, and the graph says *"Readings restarted"*. A big change in the music (quiet verse into a loud chorus through a compressor) can trigger it too; the waveform history is always kept.

**Gain Reduction (bottom):** a scrolling GR history with a light-blue fill. The scale fits the cut actually happening — **3, 6, 12 or 24 dB** — so gentle compression is as readable as heavy limiting; X = last 3 seconds. Flat at 0 = dynamically transparent; deep consistent dips = heavy compression; brief dips = peak limiting.

---

### Waveform Tab

The loudest moment of the last 2 seconds, going into the plugin and coming out of it, with the output's peak marked. Useful for transient shaping, clipping and saturation character.

- **Pre** (gray, receding) vs **Post** (cyan) overlaid, centered on the loudest peak. A new picture is taken 4 times a second.
- The row above the graph sets the window: **5 ms** (single cycles and transients), **20 ms** (the default), or **100 ms** (slower events). Drag or turn the wheel to zoom further.
- **Level-matched** (the default) draws Post at Pre's loudness, so only *shape* differences show. **As played** draws the real levels.
- **Freeze** holds the picture to study it. Press it again to let it move.
- **The headline names the shape change:** *Flat tops* (hard clipping), *Rounds off the peaks* (soft clipping / saturation), *Sharper peaks* (added edges or transients), or *Shape unchanged — just N dB quieter*. It says *Hitting 0 dBFS* when the output clips.
- **A silent output.** When the plugin silences a loud input (a closed gate, a mute), the window centers on the input's loudest moment instead, and the headline says *Silent output* with the input's peak.
- Pre is lined up with Post for the plugin's delay, so both traces show the same moment of audio. Until the delay is known the headline says *Lining up Pre and Post first* (see [Plugin Delay](#plugin-delay)).
- Look for: lines overlaid = transparent; different shape = harmonic coloration; flat tops = clipping; with **As played**, a smaller Post = gain reduction.
- **Test waves.** Waveform opens on your audio. To feed the plugin a known shape, pick one with **WAVE** in the dock (a sine, or a square, saw or triangle), set **TONE** and **LEVEL**, and press **Measure**. Pre replaces your audio with the wave, and the window turns amber while it plays, as on a TEST tab. The square, saw and triangle are band-limited: nothing above half the sample rate, so their top harmonics stop a little short of it. **LEVEL** is the wave's peak. Leaving the tab stops the wave, and a saved project opens with it off. Pre and Post are lined up by the plugin's delay as found from your music; if Scope hasn't found it yet, it finds it from the wave. Found that way, a square or triangle flipped in polarity looks the same as one delayed half a cycle, and a filter's phase shift moves the wave too, so for an exact delay play some music through the plugin first.

---

### Stereo Tab

What the plugin does to the **stereo image** — for wideners, imagers, M/S EQs, stereo bus compressors and reverbs.

**Why two plots.** Width alone can't tell you what a widener actually did, because two very different things look the same on a width meter:

| What the plugin did | Width | Correlation |
|---|---|---|
| Boosted side **level** | rises | barely moves — *louder, not wider* |
| Genuinely **decorrelated** (Haas delay, all-pass) | rises | **falls** — and may collapse in mono |

Read together, they separate honest widening from a level trick.

#### How to read the two lanes

Both share the **same X axis as an EQ** — frequency, 20 Hz to 20 kHz — so you read them like a frequency response: *what happens at each frequency*. **Pre is gray, Post is cyan, and the faint cyan band between them is what the plugin did.**

**WIDTH — how much stereo there is.** The Y axis is side energy relative to mid, in dB:

| Reading | Meaning |
|---|---|
| **−40 dB** (floor) | no side at all — **mono** at that frequency |
| **−20 dB** | side is a tenth of mid — narrow |
| **−6 dB** | side is half of mid — moderately wide |
| **0 dB** | side equals mid — very wide |
| **above 0 dB** | **more side than mid** — side-dominant, where trouble starts |

Bass sitting at the floor is normal and desirable. Most mixes live around −15 to −6 dB through the mids.

**CORRELATION — whether that stereo is safe.** The same scale as the correlation meter you already know, plotted per frequency instead of as one number:

| Reading | Meaning |
|---|---|
| **+1** | identical channels — mono, perfectly in phase |
| **+0.5 … +0.9** | normal healthy stereo |
| **0** | fully decorrelated — genuinely wide, still mono-safe |
| **negative** | **anti-phase** — L and R fight each other |
| **−1** | perfect cancellation in mono |

> **The one rule:** above 0 is mono-safe; below 0 that band partially cancels when summed to mono.

The two lanes are mathematically linked — both derive from the same measurement — but each makes a different thing obvious. Width answers *"how much stereo?"*; correlation answers *"is it real stereo, or a phase trick?"*

**Worked example.** A bus processor showing width at the floor and correlation at `+1` below 100 Hz, then width leaping to `0…+8 dB` with correlation crashing to `−0.5` above it, has widened your highs **by pushing them anti-phase rather than decorrelating them** — that content partially cancels in mono. Note the broadband **In mono** readout may still look harmless (say `−0.6 dB`), because it is energy-weighted and a correlated low end dominates it. Broadband says "safe", per-band says "anti-phase above 100 Hz" — both true, and exactly why the per-band view earns its place.

**Goniometer:** the classic 45°-rotated X/Y display — **mono draws a vertical line**, hard-panned content sits on the diagonals, and a symmetric stereo signal is vertically balanced (a lean suggests an L/R level imbalance). Post in cyan with the Pre trace drawn over it, so the narrower reference stays visible instead of being buried inside the wider one.

**Readouts:** broadband **Width**, **Phase** (correlation: `+1` in phase, `−1` anti-phase), and **In mono** (level lost when summed to mono — `0 dB` is mono-safe) for Pre and Post. Phase turns amber when it goes negative and In mono when the loss exceeds 3 dB.

> This tab reads your **program material**, so it needs stereo audio playing — the analysis-channel selector dims, since the tab uses both channels. On a mono track it says so instead of drawing a meaningless curve.

---

### Null Tab

What the plugin changed, as Post minus Pre, with Pre matched to Post in delay and level first. The graph shows the difference by frequency, relative to Pre.

- **The headline** gives how deep the two null: *Nulls to −90 dB* means Post is identical to Pre, below −60 dB is practically no change, and *Nulls only to −12 dB* means the plugin clearly changes the sound. It names the level match or polarity flip it applied, and the band that changed most (lows below 250 Hz, mids, or highs above 4 kHz).
- **Solo difference** (the headphones) turns Post's output into the difference, so you hear only what the plugin adds or takes away. While it plays, the button turns amber and reads *Soloing difference*; press it again or leave the tab to stop. It works once the plugin's delay is known, and turns itself off if the delay is lost.
- **When the difference holds most of the song**, a line above the graph says so. A null shallower than −20 dB leaves most of the music in the difference. If the plugin also keeps changing the level, as a compressor or a gate does, the line says that's why: a single level match can't follow a level that moves. A fixed EQ, trim or make-up gain doesn't count as changing the level.
- **Start over** restarts the average, for example after changing the plugin's settings.

---

## Measurement Tabs

> All measurement tabs inject a test signal through the plugin under analysis. The amber border and question line, and auto-stop ([Measurement Safety](#measurement-safety)) are active whenever they're running.

### Harmonics Tab

Harmonic-distortion analysis using a pure sine test tone. Identifies the character and intensity of even and odd harmonics H2–H8.

- **Sine · SMPTE · CCIF**, beside the title, picks the test: **Sine** for harmonics, or a two-tone intermodulation test (see [IMD](#imd-two-tone-intermodulation) below).
- **TONE** (dock) sets the tone frequency, **LEVEL** (dock) its level, and **Measure** plays it.
- **The bars** show each harmonic's level below the tone: *Test tone alone* (Pre) beside *Through your plugin* (Post). Hover over a bar for its frequency and level in dB below the tone and in dBFS. The scale's bottom follows the noise floor, down to −200 dB.
- **Measurement-grade FFT.** Harmonics has its own FFT: 32,768 points at 44.1/48 kHz (65,536 at 88.2/96 kHz, 131,072 at 176.4/192 kHz; doubled for tones below about 35 Hz) with a 7-term Blackman-Harris window. The tone is nudged by under 1 Hz onto the FFT's bin grid, so successive frames line up and are averaged coherently (16 frames, about 11 s at 48 kHz; the badge shows progress). On a clean plugin the floor sits near −190 dBFS.
- **Readouts:** THD Pre and Post (in %, or in dB once it is below 0.001 %), THD+N, individual H2–H8 levels in dBFS (Pre/Post), and the noise **Floor**. A harmonic less than 10 dB above the floor shows as `<fl`; one above Nyquist as `n/a`. The floor is also drawn as a dashed line.
- **THD+N** counts everything that isn't the tone, noise included, over the band chosen above the graph: **20-20k**, **22-22k** or **20-Nyq**. Pre's reading is the measurement's own floor, so a Post close to it is marked *at floor*.
- **Aliasing:** the last column, after H8, sums the harmonics a plugin makes above half the sample rate, which fold back into the audio band where they are no longer harmonics of the tone. Each one lands on a known frequency, and the reading looks there and nowhere else, so hiss, shaped dither, hum and modulation sidebands are never counted. A fold counts when it stands 15 dB over the noise around it. The column reads in dB below the tone, `none`, or `<fl` when nothing stood out but the noise floor is high enough to hide faint folds. At some tones (4, 8 or 12 kHz at 48 kHz, and near a quarter or a third of the sample rate) the folds land on the tone's own harmonics and can't be told apart. The column then reads `n/a`, with no number anywhere, and moving the tone a few percent fixes it. Bass tones (below about 300 Hz) are often blind over a wide range; read aliasing at 1 kHz or above. Hover over the column to see the loudest folds, each with its frequency, the harmonic it came from and its level. The headline names the aliasing when the plugin adds it; the CSV export carries both totals. A plugin that oversamples its distortion reads much lower here than one that doesn't.
- **Where aliasing starts:** press **Scan**, at the top of the readouts beside the Aliasing column, then **Measure**. Pre plays the tone in 1/3-octave steps from 500 Hz to 20 kHz, at the LEVEL you set, and each step is read exactly as the Aliasing column reads it. A step is read once two frames of its own tone are averaged, so the scan takes under a minute at 48 kHz. The plot shows the aliasing at each step. The headline says where it starts: the first step whose aliasing reaches 60 dB below the tone and is louder than what the tone carried in. A step whose folds land on harmonics shows `n/a`, as the column does. When one comes just before the onset, the headline says aliasing starts *between* the last clean step and the first that aliases. With none found, it says how far up the scan could read. A step with no clean reading within ten frames is skipped and marked, so a plugin that puts out NaN can't stall the scan. All steps are played at one LEVEL: moving it starts the scan over, and the headline says the level. The scan stops the tone when it's done, stops if you leave for a tab other than Tone or Dynamics, and is saved with the project. **Export** gives each step's aliasing, the input's own, and whether it counts. Turn **Scan** off to measure a single tone again.
- **Even harmonics** (H2/H4/H6/H8) → warm, tube/tape character; **odd** (H3/H5/H7) → harsher, transistor/digital character. THD Post near 0% = clean; 1–5% = subtle coloration; >10% = significant saturation.

#### IMD (two-tone intermodulation)

A plugin that distorts doesn't only add harmonics: with two tones playing, it also makes new tones at their sums and differences, which aren't musically related to either. Choose the standard beside the title:

- **SMPTE**: 60 Hz and 7 kHz at 4:1. The products are sidebands around 7 kHz.
- **CCIF**: 19 and 20 kHz at equal level. The products are the difference tones at 1, 18 and 21 kHz. It needs a sample rate of 44.1 kHz or more.

The tones have fixed frequencies, so the dock shows **LEVEL** alone. The tab shows one IMD figure for the standard, each product's level, and the same tones measured with nothing in between, so a clean plugin reads at the floor.

---

### EQ Curve Tab

The full **linear transfer function** of the plugin, measured with a white-noise stimulus (cross-spectrum H1 = Pre→Post). Two stacked plots:

- **Level change (dB)** — the exact frequency response (boosts/cuts), beyond what the Tone tab's averaging can show.
- **Phase shift (degrees)** — phase response, with bulk latency de-rotated out.

Over the plots, **Plugin delay** reports the measured Pre→Post delay in samples / ms, which the phase has lined up. That includes any delay Scope has already lined up for (see [Plugin Delay](#plugin-delay)). Hover for the cursor readout: the frequency, then the level, phase and **delay** (group delay, frequency-dependent) at the hairline, or `---` where the curve is too noisy to trust. **+ Store curve** keeps the curves dashed to A/B against another plugin or setting.

**One curve · L / R · M / S · By level** picks one curve (on the analysis channel), two, or a curve per drive level (below). For two, Pre plays separate noise on L and R, and Post solves the plugin's whole stereo response from it in one go. **L / R** draws the left and right curves; **M / S** the mid and side curves, so an M/S EQ's side boost shows on Side while Mid stays flat. Both show the **crosstalk** each way (L > R and R > L, or Mid > Side and Side > Mid), as the median from 100 Hz to 10 kHz. Two-curve mode needs a stereo track.

**16k · 32k · 64k** sets the resolution, the size of the measurement FFT. 16k (the default) gives 2.9 Hz steps at 48 kHz and settles in a couple of seconds; 64k gives 0.7 Hz steps for narrow bells in the bass, and takes longer to settle. Changing it restarts the measurement; a stored curve keeps its own resolution, so you can A/B across sizes. The curve runs the whole band to 20 kHz. Where the plugin's output is mostly noise rather than the stimulus (coherence under 0.5) the curve is drawn faint, and the headline verdict ignores it.

**By level** shows whether the plugin's tone changes with how hard it is driven, as a saturator's or a dynamic EQ's does. Pre plays the Distortion tab's sweep at each level in turn, quietest first, and the tab draws one level-change curve per level, each in its own color, with the levels named in the legend. **3 · 4 · 5** sets how many levels. In the dock, **TOP** sets the loudest level (−40 to 0 dBFS) and **STEP** the distance between levels (2 to 20 dB). If the levels would go below −60 dBFS, the step closes up to fit. A plugin that acts the same at every level draws the same curve at each one. The headline gives the **biggest spread** between the curves and the frequency where it is. A level where Post hears nothing, such as a gate that stays shut, is named, and its curve is left out. The levels are Pre's output, so a trim between Pre and the plugin shifts the real drive. The curves start over when the levels, the sweep length or the sample rate change. While the EQ Curve tab is measuring by level, the Distortion tab's result waits. Its Measure button takes the sweep back.

---

### Compression Tab

The **static transfer curve** (output level vs input level), measured by Pre ramping a tone's level up to 0 dBFS while Post reads output against input. Two plots side by side: output level against input level, and the gain change against input level, with the threshold marked. Reveals threshold, ratio, and knee at a glance:

- A straight 1:1 diagonal = no compression; a bend = the knee; a shallower slope above it = the ratio; downward expansion/gating shows as a steeper region below the knee.
- In the dock, **FROM** sets where the ramp starts (−60 dBFS by default, down to −100) and **TONE** its frequency (100 Hz to 10 kHz, 1 kHz by default).
- **Up only · Up and down**: with *Up only* the ramp jumps back to the start and holds there for two seconds before it rises again, so the compressor has released before the next rise; the hold isn't on the curve. With *Up and down* the ramp comes back down too, drawn in a second color, so a compressor that holds or releases slowly shows as two different curves. Its first two seconds after the ramp starts, or picks up again after the Pre Scope was bypassed, are left out while the compressor settles, and the next rise fills them in. **Slow ramp · Fast ramp** sets the ramp's speed.
- Cursor readout shows **input → output + gain reduction** at the hairline. **+ Store curve** for A/B comparison.
- Lined up for plugin delay, so a lookahead compressor or limiter reads correctly (see [Plugin Delay](#plugin-delay)).

---

### Attack / Release Tab

The measured **time response** — gain reduction vs time — captured with a level-step stimulus (Pre steps the level up at 0 ms and back down at 500 ms, every second) and synchronously averaged. The curve shows the **attack** ramp when the level jumps up and the **release** decay when it drops, with the attack marked where it reached 90 % of the cut, so you can read a compressor's attack/release behavior. Cursor readout shows **time → gain reduction** at the hairline. **+ Store curve** for A/B comparison.

Lined up for plugin delay, so lookahead doesn't show up as a fake spike at each level change (see [Plugin Delay](#plugin-delay)).

---

### Plugin Delay

Lots of plugins delay the audio: lookahead limiters, linear-phase EQs, oversampling saturators. Cubase keeps that delay even when the plugin is bypassed. If Scope compared Pre and Post sample for sample, a delayed Post would look like a different signal.

So Post measures the delay from the audio itself, to the sample, and lines Pre up with Post before it compares them. That happens on **Dynamics**, **Waveform**, **Null**, **EQ Curve**, **Compression** and **Attack / Release**. It keeps measuring twice a second while audio plays. A plugin that shifts phase, such as an EQ, scatters each measurement a few samples around the true delay, so Post lines up with the value it measures most often and only changes it when that changes: a jump (a plugin swapped, its latency changed) within a couple of seconds, a shift of a few samples within several seconds. On Dynamics, Waveform, Compression and Attack / Release, the detail line under the headline tells you what it did:

- *lined up for N samples (x ms) of plugin delay*: the delay is measured and compensated.
- *measuring plugin delay...*: it's still working it out. Give it a few seconds of audio.
- *plugin delay not measurable on this sound, assuming none*: steady sounds (a held tone, a drone) don't give a delay to measure. For those sounds the delay doesn't change the reading.

---

### Distortion Tab

**THD vs frequency** — total harmonic distortion measured from one fast sine sweep that Pre plays at the dock's **LEVEL**. It is drawn from 20 Hz to a quarter of the sample rate, with **H2** and **H3** underneath. Shows how a plugin's distortion changes with frequency (e.g. more harmonic generation in the lows from tape/tube emulations), plotted log-log over three decades that follow the reading (e.g. 0.01–10% for a saturator, 0.001–1% for a clean EQ).

- **1 s · 2 s · 4 s** sets the sweep's length: the longer ones read lower harmonics at the bottom and average more noise away.
- Each sweep measures its own noise floor, hum included, drawn dashed. A harmonic less than 10 dB above it reads `<fl`. If Post hears mostly noise, because it isn't receiving Pre's sweep, the tab says to check the routing.
- Above about a tenth of the sample rate the top harmonics pass the highest frequency the sweep can read, so THD counts fewer of them; the cursor readout says which (for example *THD (H2-H3)*).
- Cursor readout shows **frequency → THD, H2 and H3**; **+ Store curve** for A/B comparison.
- While the EQ Curve tab is measuring **By level** it has the sweep; this tab's **Measure** takes it back.

---

## Test Signal Controls

On a TEST tab the right end of the dock holds the test signal's controls: the tab's knobs, then **Measure**, which names the signal it plays (for example *Sine sweeps*) and turns amber, reading *Measuring*, while it plays. Of the LISTEN tabs only Waveform has them, for its test waves; on the others no test signal plays.

| Tab | Knobs |
|---|---|
| Waveform | **WAVE** (Sine, Square, Saw or Triangle), **TONE** (20 Hz – 20 kHz, 100 Hz by default) and **LEVEL** (−48 to −1 dBFS, the wave's peak), its own, not the Harmonics tab's |
| Harmonics, Sine | **TONE** (20 Hz – 20 kHz, 1 kHz by default) and **LEVEL** (−48 to 0 dBFS) |
| Harmonics, SMPTE or CCIF | **LEVEL** (the tones' frequencies are the standard's) |
| EQ Curve | none; with **By level**, **TOP** (−40 to 0 dBFS) and **STEP** (2 to 20 dB) |
| Compression | **FROM** (where the ramp starts) and **TONE** (100 Hz – 10 kHz) |
| Attack / Release | none |
| Distortion | **LEVEL** |

---

## Tips and Best Practices

### General
- Insert one Scope **before** the plugin and one **after** — both on the **same track/bus**.
- Use **one Scope pair** in the project. If the Scope after your plugin says **● CHECK YOUR SETUP**, read the message: it's either another Scope or a buffer bigger than 32,768 samples.
- **Live** tabs need audio playing. **Measurement** tabs generate their own stimulus, but the transport must be running (audio has to flow through the chain) — and they auto-stop when you stop playback or leave for a tab that doesn't use the signal (the Harmonics sine plays on through Tone and Dynamics).
- Use the analysis-channel selector (**L+R · L · R · Side**) to check the whole signal, one side, or the stereo difference (works on every tab but Stereo).
- Save the Scope pair as an insert chain preset to add both inserts at once. A plugin can't insert a second copy of itself, so the preset is how you get both in one step. In Cubase: set up **Scope** → plugin → **Scope** once, open the preset menu in the **Inserts** rack header, choose **Save FX Chain Preset…**, and load it on any other track. A version with only **Scope → Scope** gives you the empty pair, ready for a plugin in the slot between them.

### Live tabs
- **Tone:** use **Slow** smoothing for subtle EQ coloration; let audio run 10+ seconds before reading the averages and variance markers.
- **Dynamics:** the **30-second Avg cut** is the most musically meaningful compression reading; use **12s** for compressors and **6s** for limiters; the loudness **Change** readout flags non-unity gain.
- **Waveform:** **5 ms** for single cycles and transients, **20 ms** for a few cycles, **100 ms** for longer passages; **Freeze** to study one.
- **Null:** turn on **Solo difference** to hear exactly what the plugin adds or takes away.

### Measurement tabs
- **EQ Curve** is the most accurate way to see a plugin's exact EQ and phase — far more precise than live spectrum averaging.
- Use **+ Store curve** to A/B two plugins (or two settings) on EQ Curve, Compression, Attack / Release, Distortion and Harmonics.
- Use the title bar's camera to save a graph as a PNG, copy it, or export its numbers as CSV.
- **Harmonics:** start with the default 1 kHz tone for comparable readings; lower the frequency to inspect higher harmonics on plugins that generate many overtones.

---

## Known Limits

- **Cubase: with a plugin that adds latency ahead of the Scope after it, set the roles by hand** (each Scope's role switch: **Pre** before, **Post** after). Plugin CPU won't show in that chain.
- **Pro Tools: the two Scopes take their roles at the first Play**, because Pro Tools gives plugins no clock while stopped. They keep them after Stop, and the role switch sets them by hand at any time.
- **Audio Unit (Logic, GarageBand): closing a project may not ask you to save Scope's settings.** A change to a setting that isn't an automatable parameter (the analysis channel, the role, stored curves, the test tone and view options) doesn't mark the project as changed, so save before closing. VST3 hosts aren't affected.
- **Invalid samples from earlier in the chain are blamed on your plugin.** NaN that reaches the Scope before your plugin from a plugin ahead of it raises the warning as if your plugin made it.

