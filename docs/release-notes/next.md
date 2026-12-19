<!-- Draft for the next release. Each change adds its lines here as it lands; the release renames the file to its version and writes the summary. Keep the download line first: the release's notes start with it. -->

**Download:** [biltroyaudio.com/scope](https://biltroyaudio.com/scope). The files below are a mirror of the same downloads.

- **Removing Scope or stopping the host no longer waits on a starved thread.** Two of Scope's background tasks (the one that builds test waves and the one that measures THD+N) ran at low priority. Stopping, closing or removing Scope waits for them to finish, and on a busy computer that could hold the host up for a second or more. They now run at normal priority. Audio processing still comes first.
- **Fixed: on the Dynamics tab, the oldest part of a full history could draw Pre from the newest audio.** With a delay between the Scopes, the leftmost columns read Pre a delay back, from before the oldest audio Scope keeps, and so drew whatever had replaced it: the newest audio. A loud moment could show twice and set the waveform's zoom. Those columns now show no Pre.
