#ifndef FLITE_VOICE_H
#define FLITE_VOICE_H

#include "core/array.h"
#include "core/map.h"
#include "core/os/mutex.h"
#include "core/reference.h"
#include "scene/resources/audio_stream_sample.h"

struct cst_voice_struct;
struct cst_cg_db_struct;
struct cst_cg_score_struct;
struct cst_utterance_struct;

class FliteLine;

// A voice, and the way from text to a line. Opened once: its lines keep using it.
//   var words = voice.read("Hello there!")
//   var line = voice.plan(words)
//   var sample = line.make()
class FliteVoice : public Reference {
	GDCLASS(FliteVoice, Reference);
	friend class FliteLine;
	friend class FliteSound;

	cst_voice_struct *voice = nullptr;
	cst_cg_db_struct *db = nullptr;
	void *lexicon = nullptr; // its own, so that voices can have different words
	bool quiet_pauses = true;

	// Held while numbers are looked up, as a voice may read them from its file.
	mutable Mutex mutex;
	Map<String, PoolRealArray> timbres;

	Error _use(cst_voice_struct *p_voice);
	static String bare(const String &p_sound); // without its stress
	bool _is_sound(const String &p_sound) const;
	cst_utterance_struct *_make_utterance(const Array &p_words) const;

protected:
	static void _bind_methods();

public:
	Error open(const String &p_path, int p_models = 1, bool p_stream = false);
	bool is_open() const { return voice != nullptr; }
	Error save(const String &p_path) const;

	String get_voice_name() const;
	String get_copyright() const;
	float get_pitch() const; // Hz
	int get_mix_rate() const;
	PoolStringArray get_sounds() const;
	bool is_vowel(const String &p_sound) const;

	void set_quiet_pauses(bool p_quiet) { quiet_pauses = p_quiet; }
	bool has_quiet_pauses() const { return quiet_pauses; }

	void set_lexicon_entries(const PoolStringArray &p_entries);
	bool has_word(const String &p_word) const;

	Array read(const String &p_text) const;
	Ref<FliteLine> plan(const Array &p_words);
	Ref<FliteLine> create_line();
	PoolRealArray get_timbre(const String &p_sound);

	FliteVoice() {}
	~FliteVoice();
};

// One sound of a line, with its knobs. They do nothing at their defaults.
class FliteSound : public Reference {
	GDCLASS(FliteSound, Reference);
	friend class FliteLine;
	friend class FliteVoice;

public:
	enum Knob {
		KNOB_LENGTH,
		KNOB_PITCH,
		KNOB_MELODY,
		KNOB_LOUD,
		KNOB_MIX,
		KNOB_SIZE,
		KNOB_BREATH,
		KNOB_RASP,
		KNOB_SHAKE,
		KNOB_BRIGHT,
		KNOB_NASAL,
		KNOB_CLARITY,
		KNOB_STEADY,
		KNOB_CLOSED,
		KNOB_FLUTTER,
		KNOB_WHISTLE,
		KNOB_MAX
	};
	static const char *knob_names[KNOB_MAX];
	static float knob_default(int p_knob) { return p_knob == KNOB_LENGTH || p_knob == KNOB_MELODY ? 1.0f : 0.0f; }
	static int find_knob(const String &p_name);

private:
	FliteLine *line = nullptr; // null once the line is gone
	int index = 0;

	String sound;
	String mix_with;
	int word = -1;
	int stress = 0;
	bool vowel = false;
	bool pause = false;
	Vector<int> frames; // of each part, before length
	PoolRealArray timbre;
	float knobs[KNOB_MAX];

protected:
	static void _bind_methods();

public:
	String get_sound() const { return sound; }
	int get_word() const { return word; }
	int get_stress() const { return stress; }
	bool is_vowel() const { return vowel; }
	bool is_pause() const { return pause; }
	float get_start() const;
	float get_end() const;

	void set_frames(const PoolIntArray &p_frames);
	PoolIntArray get_frames() const;
	void set_mix_with(const String &p_sound);
	String get_mix_with() const { return mix_with; }
	void set_timbre(const PoolRealArray &p_timbre);
	PoolRealArray get_timbre() const { return timbre; }
	void set_knob(int p_knob, float p_value);
	float get_knob(int p_knob) const;

	FliteSound();
};

// What is said and how: the sounds with their knobs. Can be changed until it is made.
class FliteLine : public Reference {
	GDCLASS(FliteLine, Reference);
	friend class FliteVoice;
	friend class FliteSound;

	struct Bend {
		int knob;
		int from;
		int to;
		Vector<float> values;
	};

	// The numbers of every frame: pitch in Hz (0 without voice), 25 of the timbre, 5 of
	// how much voice is in each band.
	struct Numbers {
		int count = 0;
		Vector<float> f0;
		Vector<float> mcep;
		Vector<float> str;
		void resize(int p_count);
	};

	Ref<FliteVoice> voice;
	Array words;
	Vector<Ref<FliteSound>> sounds;
	Vector<Bend> bends;
	int seed = 1;

	cst_utterance_struct *utterance = nullptr;
	cst_cg_score_struct *score = nullptr;
	Numbers given; // by set_numbers()
	bool has_given = false;

	mutable Vector<int> starts; // first frame of each sound, and the end
	mutable bool times_dirty = true;

	mutable Mutex mutex;

	int _part_frames(const FliteSound *p_sound, int p_part) const;
	void _update_times() const;
	void _changed_times() { times_dirty = true; }
	void _predict(cst_cg_score_struct *p_score, Numbers &r_numbers, const Vector<int> &p_starts);
	Error _get_raw(Numbers &r_numbers, const Vector<int> &p_starts);
	void _curve(int p_knob, int p_smooth, const Vector<int> &p_starts, Vector<float> &r_curve) const;
	bool _is_used(int p_knob) const;

protected:
	static void _bind_methods();

public:
	enum {
		NUMBERS = 31
	};

	Array get_sounds() const;
	void set_sounds(const Array &p_sounds);
	Array get_words() const { return words; }
	int get_frame_count() const;
	float get_length() const;
	void set_seed(int p_seed) { seed = p_seed; }
	int get_seed() const { return seed; }

	void add(const String &p_knob, float p_amount, int p_from = 0, int p_to = -1);
	void multiply(const String &p_knob, float p_amount, int p_from = 0, int p_to = -1);
	void bend(const String &p_knob, int p_from, int p_to, const PoolRealArray &p_values);
	void clear_bends() { bends.clear(); }

	PoolRealArray get_numbers();
	void set_numbers(const PoolRealArray &p_numbers);

	Ref<AudioStreamSample> make(const Array &p_filters = Array());

	FliteLine() { starts.push_back(0); }
	~FliteLine();
};

#endif // FLITE_VOICE_H
