<!-- Draft for the next release. Each change adds its lines here as it lands; the release renames the file to its version and writes the summary. -->

### Changed
- **Distortion reads every harmonic, from 20 Hz.** The Distortion tab now measures with one fast sweep instead of a stepped tone. It draws THD with its H2 and H3 underneath, from 20 Hz to a quarter of the sample rate (1.3.0 covered 50 Hz to 5 kHz). A full measurement takes about 3 seconds instead of 15. Choose a 1, 2 or 4 second sweep: the longer ones read lower harmonics at the bottom.
- **Low-frequency THD reads about 1 dB lower than 1.3.0, toward the true value.** 1.3.0's stepped tone measured each step with a short frame, which read low-frequency distortion about 1 dB high (around 100 Hz). The sweep reads the exact value. Above about 1 kHz the two agree within 0.01 dB.
- **Projects with a frozen Distortion curve from 1.3.0 still open.** The frozen curve converts and draws on the new axes.
