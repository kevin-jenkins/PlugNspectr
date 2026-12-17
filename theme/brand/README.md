# Brand art

The Biltroy monogram: a cream B and a five-bar orange waveform. Each SVG has two paths, `id="letter"` and `id="wave"`; Scope draws them by id and fills them from the theme (`text.primary`, `accent.brand`), so the fills in the files are only for viewing them on their own.

| File | Use |
|---|---|
| `biltroy-mark.svg` | The master, framed 200 × 150. Drawn taller than 32 physical px: Scope's About card, and the title bar on a 2x screen. |
| `biltroy-mark-small.svg` | Up to 32 physical px, such as Scope's 20 px title bar at 1x. |

Scope embeds both (`BiltroyScope/Resources/BiltroyScopeArt.cmake`) and picks one by the height it's drawn at on the screen (`brand::markFor` in `Frame/ScopeBrand.h`).

Both share one 4:3 frame with no margin, so either fits the same layout. The small cut is the master scaled to 20 units tall, with two changes so it stays legible: the B's counters are 8% larger, and the bars are 1.3 units wide instead of 1.47, at the same centres and heights, so the gaps between them stay cleaner. The Scope UI tests check that link and that the small cut reads better than the master at 16, 20 and 24 px.
