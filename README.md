# Flite TTS addon for Godot 3.6
Flite TTS module for use in Kemoverse Online

- `FliteTTS` speaks text with Flite's markup, as before.
- `FliteVoice`, `FliteLine` and `FliteSound` speak a line as a score: a list of sounds with knobs.
  `voice.read(text)` gives the sounds of each word, `voice.plan(words)` the line, `line.make()` the audio.
  The class reference is in `doc_classes/`.

## Voices
The engine has none of its own, they are opened from files: `voice.open("res://voices/slt.voice8")`.
Add `*.voice8` to the export filter.

`.flitevox` files, and compact `.voice8` files made from them with `FliteVoice.save()`: one of the
three models, in 8 bits. A compact voice is used as it lies, and is in memory once for all who speak
with it.

`voices/cmu_us_slt.voice8` is there to be copied into a project, it isn't built in. Its authors' notice
(Carnegie Mellon University) is in the file, see `FliteVoice.get_copyright()`; a game has to show it,
and say that the voice was changed.

## Flite
`flite/` and `flite_src/` are Flite with these changes:
- `src/cg/` is rewritten for the one kind of voice that there are files of: `cst_cg_voice.c` (files),
  `cst_cg.c` (sounds -> numbers), `cst_mlpg.c` (smooth curves), `cst_mlsa.c` (numbers -> audio).
  All in `float`; with the same random numbers it gives the same audio as the original with
  four filter stages, but for single pulses that land one sample apart.
- Loud audio is limited instead of wrapping around, and noise is the same on every run and device.
- `cst_synth.c`: a word with the same phones as the one before is not skipped.
- Only the folders listed in `SCsub` are built.
