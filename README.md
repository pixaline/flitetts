# Flite TTS addon for Godot 3.6
Flite TTS module for use in Kemoverse Online

- `FliteVoice`, `FliteLine` and `FliteSound` speak a line as a score: a list of sounds with knobs.
  `voice.read(text)` gives the sounds of each word, `voice.plan(words)` the line, `line.make()` the audio.
  The class reference is in `doc_classes/`.

## Voices
The engine has none of its own, they are opened from files: `voice.open("res://voices/slt.voice8")`.
Add `*.voice8` to the export filter.

A `.voice8` file has one of the three models of a Clustergen voice, in 8 bits, and Flite's dictionary
and spelling rules: they aren't in the engine. In memory, all who speak with the same file share it. With
`stream`, only the names and the index of the dictionary are (about 35 KB); the rest is read while speaking,
so the parts of each third of a sound, its trees and its rows, lie together. The layout is described in
`flite_src/src/cg/cst_cg_voice.c`.

Files are made by `compact_voice.py` (in Kemoverse's `VoiceTest/`), from those of version 1. The version is
checked when a file is opened. Version 1 was made from `.flitevox` files by the engine as it was before
2026-12-25; it had the reader for those, and the class `FliteTTS` with SSML.

There are no voice files in this repository; Kemoverse uses `cmu_us_slt.voice8`. Its authors' notice
(Carnegie Mellon University) is in the file, see `FliteVoice.get_copyright()`; a game has to show it,
and say that the voice was changed.

## Flite
`flite/` and `flite_src/` are Flite with these changes:
- `src/cg/` is rewritten for the one kind of voice that there are files of: `cst_cg_voice.c` (files),
  `cst_cg.c` (sounds -> numbers, one type of state after the other), `cst_mlpg.c` (smooth curves), `cst_mlsa.c` (numbers -> audio).
  All in `float`; with the same random numbers it gives the same audio as the original with
  four filter stages, but for single pulses that land one sample apart.
- Loud audio is limited instead of wrapping around, and noise is the same on every run and device.
- `cst_synth.c`: a word with the same phones as the one before is not skipped.
- `cst_lexicon.c`: the dictionary can lie in pages, of which only the one with the word is read. Of a word
  that is there twice, always the same entry is found.
- Gone: the voice loading of `flite.c`, SSML, the models for lengths and melody of other kinds of voices.
- Only the folders listed in `SCsub` are built.
