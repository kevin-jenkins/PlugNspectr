<!-- Draft for the next release. Each change adds its lines here as it lands; the release renames the file to its version and writes the summary. -->

### Added
- **Your own defaults.** Set Scope up the way you like it, then press **Save as default** in About and settings (the info button, top right). Every new Scope opens that way: tab, analysis channel, test tone, view options and window size. A project you reopen still comes back as you saved it, and stored curves stay with their project. **Reset to factory** forgets them. The README says where the file is kept.
- **EQ curve by drive level.** The EQ Curve tab's new **By level** mode shows whether your plugin's tone changes with how hard it is driven, as a saturator's or a dynamic EQ's does. Pre plays a sweep at three to five levels in turn. Each level's curve is drawn in its own colour, in either curve palette, and the headline gives the biggest spread between the curves. Set the loudest level and the step between levels in the dock.
- **Colour-blind-safe curve colours.** About and settings offers curve colours chosen so Pre, Post, their averages and the second curve stay apart with protanopia and deuteranopia. The choice applies at once to every open Scope window, and is kept for every project after.

### Removed
- **PlugNspectr Pre and Post are retired: Biltroy Scope replaces them.** Scope is one plugin that takes the Pre or Post role from its place in the chain, and measures the same way. This release ships Scope only. PlugNspectr 1.3.0 stays on the releases page, and projects that use it keep working with it installed. Scope doesn't take their place in an old project: add Scope where you want it.

### Added
- **Intermodulation distortion on the Harmonics tab.** Beside the title, choose Sine for the harmonics, or SMPTE (60 Hz and 7 kHz at 4:1) or CCIF (19 and 20 kHz). Pre plays the two tones and Scope reads the products your plugin makes: SMPTE's sidebands around 7 kHz, and CCIF's difference tones at 1, 18 and 21 kHz. The tab shows one IMD figure for the standard, each product's level, and the same tones measured with nothing in between, so a clean plugin reads at the floor. CCIF needs a sample rate of 44.1 kHz or more.

### Changed
- **Distortion reads every harmonic, from 20 Hz.** The Distortion tab now measures with one fast sweep instead of a stepped tone. It draws THD with its H2 and H3 underneath, from 20 Hz to a quarter of the sample rate (1.3.0 covered 50 Hz to 5 kHz). A full measurement takes about 3 seconds instead of 15. Choose a 1, 2 or 4 second sweep: the longer ones read lower harmonics at the bottom.
- **Low-frequency THD reads about 1 dB lower than 1.3.0, toward the true value.** 1.3.0's stepped tone measured each step with a short frame, which read low-frequency distortion about 1 dB high (around 100 Hz). The sweep reads the exact value. Above about 1 kHz the two agree within 0.01 dB.
- **Distortion knows its noise floor.** Each sweep measures its own noise, hum included. A harmonic less than 10 dB above it reads `<fl`, as on the Harmonics tab, and the floor is drawn dashed. If Post hears mostly noise, because it isn't receiving Pre's sweep (Pre after the plugin, Post on another track, or a send), the tab says to check the routing instead of showing a number. A long reverb tail can raise the floor; a longer sweep helps.
- **Above about a tenth of the sample rate, THD counts fewer harmonics.** The top harmonics pass the highest frequency the sweep can read (about 22 kHz at 48 kHz). The cursor readout says which ones are included, for example "THD (H2-H3)".
