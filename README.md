# Flite for Godot 3

An engine module that makes characters speak English, offline, on anything from a PC to a handheld
with 32 MB of memory. It is built on [Flite](http://cmuflite.org), Carnegie Mellon University's small
speech synthesizer, and its CLUSTERGEN voices.

A line is a score, not only a sound: each sound in it has a pitch, a length, a loudness and a dozen
other knobs that a script can turn before the audio is made. So one voice file can be many characters,
in many moods. The start and end of every sound are known, for subtitles and mouths.

| Class | |
|---|---|
| `FliteVoice` | a voice from a file. `read(text)` gives the words and their sounds, `plan(words)` a line |
| `FliteLine` | the line. `make()` gives an `AudioStreamSample` |
| `FliteSound` | one sound of a line, with its knobs |

All methods are in the class reference: `doc_classes/`, or the editor's help once it is built in.

- English only. Words that aren't in the dictionary are spoken by rules, or as you say:
  `voice.set_lexicon_entries(PoolStringArray(["godot : g ow0 d ow1"]))`.
- No SSML, and no speech recognition.

## Adding it to the engine

It needs Godot 3's source; it isn't a plugin. It is used in a fork of 3.7 (in development), and all of its files compile
with 3.6-stable. Other 3.x versions weren't tried. It isn't for Godot 4, whose classes and modules work differently.

    git clone -b 3.6-stable --depth 1 https://github.com/godotengine/godot
    cd godot
    git clone https://github.com/pixaline/flitetts modules/flitetts
    scons platform=x11 tools=yes target=release_debug -j8
    scons platform=x11 tools=no target=release -j8

The folder has to be called `flitetts`. The first `scons` makes the editor, the second an export template,
which has to be chosen in the export preset as the custom one: the official templates don't have
the module. For other platforms see Godot's documentation on compiling; nothing here is special to one.
`module_flitetts_enabled=no` leaves it out.

## Getting a voice

There are no voices in this repository. The module reads `.voice8` files, which are made from Flite's `.flitevox` files:

1. Download one, such as `cmu_us_slt.flitevox`, from `http://festvox.org/flite/packed/flite-2.1/voices/`.
2. Convert it. This needs Python 3, without any packages:

       mkdir voices
       python3 modules/flitetts/tools/make_voice8.py cmu_us_slt.flitevox voices

3. Copy `voices/cmu_us_slt.voice8` into your project, such as to `res://voices/`.
4. In every export preset, add `*.voice8` to "Filters to export non-resource files/folders". Godot doesn't
   know the file type, so without this the voice is missing in the exported game.

A `.voice8` has 2.3 to 4.7 MB (a `.flitevox` 6 to 28), 0.5 of it the dictionary. It keeps one
of the three models of a voice, in 8 instead of 16 bits. It was checked with 18 of the
`cmu_us_*` voices; other languages are refused. Converter and module belong together: a `.voice8` of another
version gives an error when it is opened, and has to be made again.

`open()` takes any path that Godot's `File` can read: `res://`, also inside an exported `.pck`, `user://`, and plain paths
of the system. All three work whole and streamed.

## Speaking

A script for an `AudioStreamPlayer`. An `AudioStreamPlayer2D` or `3D` works the same way.

```gdscript
extends AudioStreamPlayer

var voice = FliteVoice.new()
var thread = Thread.new()


func _ready():
	# The last argument leaves the voice in its file, see "Very little memory".
	# The one before it has no effect.
	if voice.open("res://voices/cmu_us_slt.voice8", 1, true) == OK:
		say("Hello there! It is a lovely day.")


func say(text):
	if thread.is_active():
		return # still making the last one
	thread.start(self, "_make", text)


func _make(text):
	var line = voice.plan(voice.read(text))
	line.add("pitch", 2) # semitones, for all sounds
	line.multiply("melody", 1.4) # livelier
	for sound in line.sounds:
		if sound.is_vowel and sound.stress == 1:
			sound.length = 1.2
	call_deferred("_made", line.make())


func _made(sample):
	thread.wait_to_finish()
	stream = sample
	play()


func _exit_tree():
	if thread.is_active():
		thread.wait_to_finish()
```

In a script that also has to run in an engine without the module, use `ClassDB.class_exists("FliteVoice")` and
`ClassDB.instance("FliteVoice")` instead of the name.

## Threads

Making a line takes a few milliseconds on a PC, and up to seconds on an old console, so do it on a thread.

- `read()` and `plan()`, of all voices, wait for each other: this part of Flite isn't made for threads.
- `make()` runs at the same time for different lines. Lines of the same `FliteVoice` wait for each other
  while their numbers are looked up, not while the audio is made.
- Don't change a line while it is made.

## Very little memory

Written for devices with 32 to 64 MB for everything, such as the PSP, the PS2 and the 3DS. With
`stream` (the third argument of `open()`), nearly all of the voice stays in its file and is read while a line is made. The audio is
the same, bit for bit.

**What it takes.** Measured on 64-bit Linux with `cmu_us_slt` (4.1 MB) by counting every allocation. On 32 bits
pointers are half as large, so the open voice and the planned line take less.

| | streamed | whole |
|---|---|---|
| an open voice | 39 KB | 4.1 MB |
| the same file opened once more | 39 KB | 32 KB |
| `read()`, for the moment: only words of the dictionary, or your own | 6 to 14 KB | 6 KB |
| `read()`, for the moment: with other words | 0.17 to 0.38 MB, 153 KB of it the spelling rules | 0.02 to 0.23 MB |
| a planned line, until it is freed | 30 to 40 KB for each second | the same |
| the audio, until it is freed | 32 KB for each second | the same |

The program grows by at most 0.25 MB (all of the module's object files for the PSP, built for size; the linker drops some). It has neither the dictionary (410 KB) nor the
spelling rules (153 KB): they are in the voice file.

`make()` needs the most, for the moment, streamed or not. Its buffers grow in powers of two, so it goes in steps:

| length of the line | 1 s | 2 s | 3 s | 4 s | 4.1 to 6 s | 8 s | 8.2 to 12 s | 17 s |
|---|---|---|---|---|---|---|---|---|
| `make()`, with its audio | 0.28 MB | 0.33 MB | 0.57 MB | 0.66 MB | 1.1 MB | 1.3 MB | 2.1 to 2.2 MB | 4.2 MB |

**Reading, when streamed.** This hardly depends on the length of a line, as each part of the voice
is read once for a line, however often its sound comes up.

| | reads | together |
|---|---|---|
| opening | 21 | 18 KB |
| `read()` | about 2 for a word | 2 KB each, and the rules once |
| `plan()` | 1 | 40 KB |
| `make()`, "Hello." | 45 | 119 KB |
| `make()`, five words, 2 s | 110 | 0.2 MB |
| `make()`, 4 to 17 s | 300 to 330 | 0.6 to 0.7 MB |
| `make()`, 4 s with a second sound mixed in (`mix_with`) | 540 | 1.1 MB |

**Time.**

| | `read()` | `plan()` | `make()` |
|---|---|---|---|
| Ryzen 7 5700G, 4.3 s of audio, streamed | 0.7 ms | 2.2 ms | 12 ms |
| the same, whole | 0.6 ms | 2.4 ms | 11 ms |
| PSP at 333 MHz, 4.9 s, streamed, debug build, **emulated** (PPSSPP) | 31 ms | 41 ms | 564 ms |
| 3DS, the first model, 4.9 s, streamed, debug build, **emulated** (Azahar) | 110 ms | 52 ms | 993 ms |

The time grows with the length of the line, nearly all of it in `make()`. Emulators don't show what a real memory stick or
SD card adds for some 300 reads, and the consoles themselves weren't measured. These two had nothing else to do: beside a running
game, a thread only gets the time that the game leaves, and a line took 4 to 8 seconds on an emulated PS2 and 3DS.

**Threads.** Everything together used less than 16 KB of stack on x86-64. The console builds
ran with stacks of 256 KB, far more than needed.

**What to do**
- Open the voice streamed, once, and share it between all who speak. Give each their own knobs, not their own file.
- Keep lines short: under 4 seconds, or cut at the ends of sentences and make the next one while the last one plays.
- Make one line at a time. Two at once need the memory twice.
- Free a `FliteLine` once its audio is there, and the audio once it was heard.
- `set_lexicon_entries()` for names and made-up words saves loading the spelling rules (153 KB) for them.
- Leave out `mix_with`, which works a line out twice, and the filters `echo` and `room`, which make it
  longer: `room` took 0.26 MB more for a line of 2 seconds.
- Make lines that never change beforehand, and ship them as sounds: `AudioStreamSample.save_to_wav()`.
- Use `optimize=size` for the template. The parts that take the time are built with `-O2` all the same.

**What it costs**
- Quality: streaming costs none. The `.voice8` format itself does: one model of three, in 8 bits. By how much wasn't measured; compare
  with the original in Flite if it matters to you.
- Speed: streaming cost 1 ms of 14 on the PC. On a console it is the time of the reads.
- A streamed voice keeps its file open. Without `stream`, nothing is read after `open()`.

## Licenses

- The module's own code, which is all that is outside `flite/` and `flite_src/`, and the converter: MIT, `LICENSE.txt`.
- `flite/`, `flite_src/` and the dictionary and rules in `tools/cmulex/` are Flite's, also where they were changed or rewritten:
  `LICENSE-Flite.txt`, and the notice in each file. It is as free as MIT. A game with this module has to show both.
- Each voice has a notice of its own, which the converter keeps: `voice.get_copyright()`. Show it with your game too, and say that the
  voice was changed. For some voices it only says "unknown" (`aew`, `ahw`, `awb`, `clb`, `eey`, `fem`, `lnh`, `slp`): ask Flite's
  authors before you ship one of those. The other ten have Flite's terms.

## What was changed in Flite

- `src/cg/` is rewritten for `.voice8` files: `cst_cg_voice.c` (files, their layout is described there),
  `cst_cg.c` (sounds -> numbers, one type of state after the other), `cst_mlpg.c` (smooth curves), `cst_mlsa.c` (numbers -> audio).
  All in `float`; with the same random numbers it gives the same audio as the original with
  four filter stages, but for single pulses that land one sample apart.
- Loud audio is limited instead of wrapping around, and noise is the same on every run and device.
- `cst_synth.c`: a word with the same phones as the one before is not skipped.
- `cst_lexicon.c`: the dictionary can lie in pages, of which only the one with the word is read. Of a word
  that is there twice, always the same entry is found.
- Gone: the reader for `.flitevox`, the voice loading of `flite.c`, SSML, the models for lengths and melody of other kinds of voices.
- Only the folders listed in `SCsub` are built. `tools/` isn't.
