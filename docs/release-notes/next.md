<!-- Draft for the next release. Each change adds its lines here as it lands; the release renames the file to its version and writes the summary. Keep the download line first: the release's notes start with it. -->

**Download:** [biltroyaudio.com/scope](https://biltroyaudio.com/scope). The files below are a mirror of the same downloads.

- **Removing Scope or stopping the host no longer waits on a starved thread.** Two of Scope's background tasks (the one that builds test waves and the one that measures THD+N) ran at low priority. Stopping, closing or removing Scope waits for them to finish, and on a busy computer that could hold the host up for a second or more. They now run at normal priority. Audio processing still comes first.
