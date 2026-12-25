# Que series: the release plugins

QueMorph, QueCepstral and QueFractal, as they are called on the website. Same sound code, settings and controls as Rice's own
QueSlide, Quefrency and QueFractal; new names, and one shared window (`Shared/QueWindow.h`) that looks like the website.

- Rice's own plugins keep their old names and stay as they are, because his projects use them. Never install these over them.
- An older plugin of his is also called QueMorph (`QueMorph_FX`), and so is his own QueFractal. Copying the release files into the
  plugin folder of his Mac would replace those files, so the builds here are not copied anywhere by themselves.
- Showcase plays its own copies from `Showcase_App/plugins/`.
- The sound code is copied from `QueSlide_FX`, `Quefrency_FX` and `QueFractal_FX`. After a change there, copy it here too.

Build: `cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j8`

## The signs on the knobs

Every knob carries a real Egyptian hieroglyph whose meaning hints at what the knob does (a heart for the dynamics, a scarab, "to become", for the morph).
`Signs/signs.py` is the only place to change them: one line per knob with the sign, the Egyptian word, the meaning and what the knob does.
Run it to write `Shared/QueSigns.h`, then build. With a path it also writes the website's script.
The meanings are not explained in the plugins or on the website: finding out is the fun part (Rice).
Outlines: Noto Sans Egyptian Hieroglyphs, SIL Open Font License.
