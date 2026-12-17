# Brand art

The Biltroy monogram: a cream B and a five-bar orange waveform. Each SVG has two paths, `id="letter"` and `id="wave"`; Scope draws them by id and fills them from the theme (`text.primary`, `accent.brand`), so the fills in the files are only for viewing them on their own.

| File | Use |
|---|---|
| `biltroy-mark.svg` | The master, 204 × 152. Sizes above about 32 px. |
| `biltroy-mark-small.svg` | 16–24 px, such as Scope's 20 px title bar. Embedded into Scope (`BiltroyScope/Resources/BiltroyScopeArt.cmake`). |

The small mark is the master scaled to 20 units tall with its margin trimmed, and two changes so it stays legible: the B's counters are 8% larger, and the bars are 1.3 units wide instead of 1.47, at the same centres and heights, so the gaps between them stay open.
