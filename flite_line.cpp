#include "flite_voice.h"

#include "core/io/marshalls.h"
#include "core/local_vector.h"
#include "core/math/math_funcs.h"
#include "flite_common.h"

extern "C" {
#include "flite/cst_cg.h"
#include "flite/cst_vocoder.h"
#include "flite/flite.h"
}

#define MCEP CST_CG_MCEP
#define STR CST_CG_STR

// ---------------------------------------------------------------- sounds

const char *FliteSound::knob_names[KNOB_MAX] = {
	"length", "pitch", "melody", "loud", "mix", "size", "breath", "rasp", "shake",
	"bright", "nasal", "clarity", "steady", "closed", "flutter", "whistle"
};

int FliteSound::find_knob(const String &p_name) {
	for (int i = 0; i < KNOB_MAX; i++) {
		if (p_name == knob_names[i]) {
			return i;
		}
	}
	return -1;
}

float FliteSound::get_start() const {
	ERR_FAIL_COND_V_MSG(!line, 0.0f, "The line of this sound is gone.");
	line->_update_times();
	return line->starts[index] * line->voice->db->frame_advance;
}

float FliteSound::get_end() const {
	ERR_FAIL_COND_V_MSG(!line, 0.0f, "The line of this sound is gone.");
	line->_update_times();
	return line->starts[index + 1] * line->voice->db->frame_advance;
}

void FliteSound::set_frames(const PoolIntArray &p_frames) {
	ERR_FAIL_COND_MSG(p_frames.size() != frames.size(), "This sound has " + itos(frames.size()) + " parts.");
	for (int i = 0; i < p_frames.size(); i++) {
		frames.write[i] = MAX(1, p_frames[i]);
	}
	if (line) {
		line->_changed_times();
	}
}

PoolIntArray FliteSound::get_frames() const {
	PoolIntArray out;
	for (int i = 0; i < frames.size(); i++) {
		out.push_back(frames[i]);
	}
	return out;
}

void FliteSound::set_mix_with(const String &p_sound) {
	ERR_FAIL_COND_MSG(line && !p_sound.empty() && !line->voice->_is_sound(p_sound), "This voice has no sound \"" + p_sound + "\".");
	mix_with = p_sound;
}

void FliteSound::set_timbre(const PoolRealArray &p_timbre) {
	ERR_FAIL_COND_MSG(p_timbre.size() != 0 && p_timbre.size() != FliteLine::NUMBERS, "A timbre has 31 numbers, as get_timbre() returns them.");
	timbre = p_timbre;
}

void FliteSound::set_knob(int p_knob, float p_value) {
	ERR_FAIL_INDEX(p_knob, KNOB_MAX);
	knobs[p_knob] = p_value;
	if (line && (p_knob == KNOB_LENGTH || p_knob == KNOB_CLOSED)) {
		line->_changed_times();
	}
}

float FliteSound::get_knob(int p_knob) const {
	ERR_FAIL_INDEX_V(p_knob, KNOB_MAX, 0.0f);
	return knobs[p_knob];
}

FliteSound::FliteSound() {
	for (int i = 0; i < KNOB_MAX; i++) {
		knobs[i] = knob_default(i);
	}
}

void FliteSound::_bind_methods() {
	ClassDB::bind_method(D_METHOD("get_sound"), &FliteSound::get_sound);
	ClassDB::bind_method(D_METHOD("get_word"), &FliteSound::get_word);
	ClassDB::bind_method(D_METHOD("get_stress"), &FliteSound::get_stress);
	ClassDB::bind_method(D_METHOD("is_vowel"), &FliteSound::is_vowel);
	ClassDB::bind_method(D_METHOD("is_pause"), &FliteSound::is_pause);
	ClassDB::bind_method(D_METHOD("get_start"), &FliteSound::get_start);
	ClassDB::bind_method(D_METHOD("get_end"), &FliteSound::get_end);
	ClassDB::bind_method(D_METHOD("set_frames", "frames"), &FliteSound::set_frames);
	ClassDB::bind_method(D_METHOD("get_frames"), &FliteSound::get_frames);
	ClassDB::bind_method(D_METHOD("set_mix_with", "sound"), &FliteSound::set_mix_with);
	ClassDB::bind_method(D_METHOD("get_mix_with"), &FliteSound::get_mix_with);
	ClassDB::bind_method(D_METHOD("set_timbre", "timbre"), &FliteSound::set_timbre);
	ClassDB::bind_method(D_METHOD("get_timbre"), &FliteSound::get_timbre);
	ClassDB::bind_method(D_METHOD("_set_knob", "knob", "value"), &FliteSound::set_knob);
	ClassDB::bind_method(D_METHOD("_get_knob", "knob"), &FliteSound::get_knob);

	const int read_only = PROPERTY_USAGE_EDITOR;
	ADD_PROPERTY(PropertyInfo(Variant::STRING, "sound", PROPERTY_HINT_NONE, "", read_only), "", "get_sound");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "word", PROPERTY_HINT_NONE, "", read_only), "", "get_word");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "stress", PROPERTY_HINT_NONE, "", read_only), "", "get_stress");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "is_vowel", PROPERTY_HINT_NONE, "", read_only), "", "is_vowel");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "is_pause", PROPERTY_HINT_NONE, "", read_only), "", "is_pause");
	// No usage: the editor asks every class for its default values, and these need a line.
	ADD_PROPERTY(PropertyInfo(Variant::REAL, "start", PROPERTY_HINT_NONE, "", 0), "", "get_start");
	ADD_PROPERTY(PropertyInfo(Variant::REAL, "end", PROPERTY_HINT_NONE, "", 0), "", "get_end");
	ADD_PROPERTY(PropertyInfo(Variant::POOL_INT_ARRAY, "frames"), "set_frames", "get_frames");
	ADD_PROPERTY(PropertyInfo(Variant::STRING, "mix_with"), "set_mix_with", "get_mix_with");
	ADD_PROPERTY(PropertyInfo(Variant::POOL_REAL_ARRAY, "timbre"), "set_timbre", "get_timbre");
	for (int i = 0; i < KNOB_MAX; i++) {
		ADD_PROPERTYI(PropertyInfo(Variant::REAL, knob_names[i]), "_set_knob", "_get_knob", i);
	}
}

// ---------------------------------------------------------------- times

// Half way goes to the even number, as in the scripts that the recipes come from.
static int _round(float p_x) {
	const int down = (int)Math::floor(p_x);
	const float rest = p_x - down;
	return rest > 0.5f || (rest == 0.5f && (down & 1)) ? down + 1 : down;
}

int FliteLine::_part_frames(const FliteSound *p_sound, int p_part) const {
	int n = p_sound->frames[p_part];
	if (!score) {
		return n; // only numbers, which can't be stretched
	}
	n = MAX(1, _round(n * p_sound->knobs[FliteSound::KNOB_LENGTH]));
	const float closed = p_sound->knobs[FliteSound::KNOB_CLOSED];
	if (p_part == 0 && closed > 0.0f) {
		n = MAX(n, _round(5.0f + 5.0f * closed));
	}
	return n;
}

void FliteLine::_update_times() const {
	MutexLock lock(mutex);
	if (!times_dirty) {
		return;
	}
	starts.resize(sounds.size() + 1);
	int at = 0;
	for (int i = 0; i < sounds.size(); i++) {
		starts.write[i] = at;
		for (int j = 0; j < sounds[i]->frames.size(); j++) {
			at += _part_frames(sounds[i].ptr(), j);
		}
	}
	starts.write[sounds.size()] = at;
	times_dirty = false;
}

int FliteLine::get_frame_count() const {
	_update_times();
	return starts[sounds.size()];
}

float FliteLine::get_length() const {
	return voice.is_valid() ? MAX(0, get_frame_count() - 1) * voice->db->frame_advance : 0.0f;
}

Array FliteLine::get_sounds() const {
	Array out;
	out.resize(sounds.size());
	for (int i = 0; i < sounds.size(); i++) {
		out[i] = sounds[i];
	}
	return out;
}

// GDScript writes the array back after "line.sounds[1].pitch = 2".
void FliteLine::set_sounds(const Array &p_sounds) {
	bool same = p_sounds.size() == sounds.size();
	for (int i = 0; same && i < sounds.size(); i++) {
		same = Ref<FliteSound>(p_sounds[i]) == sounds[i];
	}
	ERR_FAIL_COND_MSG(!same, "The sounds of a line can be changed, but not replaced. Plan a new line.");
}

// ---------------------------------------------------------------- knobs

void FliteLine::add(const String &p_knob, float p_amount, int p_from, int p_to) {
	const int knob = FliteSound::find_knob(p_knob);
	ERR_FAIL_COND_MSG(knob < 0, "There is no knob \"" + p_knob + "\".");
	const int to = p_to < 0 ? sounds.size() - 1 : MIN(p_to, sounds.size() - 1);
	for (int i = MAX(0, p_from); i <= to; i++) {
		sounds.write[i]->knobs[knob] += p_amount;
	}
	_changed_times();
}

void FliteLine::multiply(const String &p_knob, float p_amount, int p_from, int p_to) {
	const int knob = FliteSound::find_knob(p_knob);
	ERR_FAIL_COND_MSG(knob < 0, "There is no knob \"" + p_knob + "\".");
	const int to = p_to < 0 ? sounds.size() - 1 : MIN(p_to, sounds.size() - 1);
	for (int i = MAX(0, p_from); i <= to; i++) {
		sounds.write[i]->knobs[knob] *= p_amount;
	}
	_changed_times();
}

void FliteLine::bend(const String &p_knob, int p_from, int p_to, const PoolRealArray &p_values) {
	Bend b;
	b.knob = FliteSound::find_knob(p_knob);
	ERR_FAIL_COND_MSG(b.knob < 0, "There is no knob \"" + p_knob + "\".");
	ERR_FAIL_COND_MSG(b.knob == FliteSound::KNOB_LENGTH || b.knob == FliteSound::KNOB_CLOSED || b.knob == FliteSound::KNOB_FLUTTER || b.knob == FliteSound::KNOB_STEADY || b.knob == FliteSound::KNOB_MIX, "\"" + p_knob + "\" belongs to a whole sound and can't bend.");
	b.from = p_from;
	b.to = p_to < 0 ? sounds.size() - 1 : p_to;
	ERR_FAIL_INDEX(b.from, sounds.size());
	ERR_FAIL_INDEX(b.to, sounds.size());
	ERR_FAIL_COND(b.to < b.from || p_values.size() == 0);
	b.values.resize(p_values.size());
	for (int i = 0; i < p_values.size(); i++) {
		b.values.write[i] = p_values[i];
	}
	bends.push_back(b);
}

bool FliteLine::_is_used(int p_knob) const {
	const float normal = FliteSound::knob_default(p_knob);
	for (int i = 0; i < sounds.size(); i++) {
		if (sounds[i]->knobs[p_knob] != normal) {
			return true;
		}
	}
	for (int i = 0; i < bends.size(); i++) {
		if (bends[i].knob == p_knob) {
			return true;
		}
	}
	return false;
}

// The average of p_half frames before and after. p_step: the numbers are this far apart.
static void _smooth(float *p_v, int p_count, int p_half, LocalVector<float> &p_work, int p_step = 1) {
	if (p_half <= 0 || p_count == 0) {
		return;
	}
	p_work.resize(p_count);
	for (int i = 0; i < p_count; i++) {
		p_work[i] = p_v[i * p_step];
	}
	float sum = 0.0f;
	int a = 0, b = 0;
	for (int i = 0; i < p_count; i++) {
		const int from = MAX(0, i - p_half);
		const int to = MIN(p_count, i + p_half + 1);
		while (b < to) {
			sum += p_work[b++];
		}
		while (a < from) {
			sum -= p_work[a++];
		}
		p_v[i * p_step] = sum / (to - from);
	}
}

void FliteLine::_curve(int p_knob, int p_smooth, const Vector<int> &p_starts, Vector<float> &r_curve) const {
	const int count = p_starts[sounds.size()];
	r_curve.resize(count);
	float *c = r_curve.ptrw();
	for (int i = 0; i < sounds.size(); i++) {
		for (int j = p_starts[i]; j < p_starts[i + 1]; j++) {
			c[j] = sounds[i]->knobs[p_knob];
		}
	}
	for (int k = 0; k < bends.size(); k++) {
		const Bend &b = bends[k];
		if (b.knob != p_knob) {
			continue;
		}
		const int from = p_starts[b.from], to = p_starts[b.to + 1], last = b.values.size() - 1;
		for (int j = from; j < to; j++) {
			const float x = (float)(j - from) / (to - from) * last;
			const int at = MIN((int)x, MAX(0, last - 1));
			float t = CLAMP(x - at, 0.0f, 1.0f);
			t = t * t * (3.0f - 2.0f * t);
			c[j] += b.values[at] + (b.values[MIN(at + 1, last)] - b.values[at]) * t;
		}
	}
	LocalVector<float> work;
	_smooth(c, count, p_smooth, work);
}

// ---------------------------------------------------------------- the raw numbers

void FliteLine::Numbers::resize(int p_count) {
	count = p_count;
	f0.resize(p_count);
	mcep.resize(p_count * MCEP);
	str.resize(p_count * STR);
}

void FliteLine::_predict(cst_cg_score *p_score, Numbers &r_numbers, const Vector<int> &p_starts) {
	LocalVector<int> frames;
	for (int i = 0; i < sounds.size(); i++) {
		for (int j = 0; j < sounds[i]->frames.size(); j++) {
			frames.push_back(_part_frames(sounds[i].ptr(), j));
		}
	}
	{
		MutexLock lock(voice->mutex);
		cg_score_set_frames(p_score, frames.ptr());
		cg_score_predict(p_score);
	}
	r_numbers.resize(p_score->num_frames);
	memcpy(r_numbers.f0.ptrw(), p_score->f0, sizeof(float) * r_numbers.count);
	memcpy(r_numbers.mcep.ptrw(), p_score->mcep, sizeof(float) * r_numbers.count * MCEP);
	memcpy(r_numbers.str.ptrw(), p_score->str, sizeof(float) * r_numbers.count * STR);
	cst_free(p_score->f0);
	cst_free(p_score->mcep);
	cst_free(p_score->str);
	p_score->f0 = p_score->mcep = p_score->str = nullptr;

	if (voice->quiet_pauses) {
		// Leave out the room that the voice was recorded in. Not at the edges, so that no
		// word loses its end.
		Vector<float> cut;
		cut.resize(r_numbers.count);
		float *c = cut.ptrw();
		memset(c, 0, sizeof(float) * r_numbers.count);
		for (int i = 0; i < sounds.size(); i++) {
			if (!sounds[i]->pause) {
				continue;
			}
			const int to = p_starts[i + 1] - (i < sounds.size() - 1 ? 4 : 0);
			for (int j = p_starts[i] + (i > 0 ? 8 : 0); j < to; j++) {
				c[j] = 1.0f;
			}
		}
		LocalVector<float> work;
		_smooth(c, r_numbers.count, 4, work);
		float *m = r_numbers.mcep.ptrw();
		for (int i = 0; i < r_numbers.count; i++) {
			m[i * MCEP] -= 8.0f * c[i];
		}
	}
}

Error FliteLine::_get_raw(Numbers &r_numbers, const Vector<int> &p_starts) {
	if (has_given) {
		if (given.count == p_starts[sounds.size()]) {
			r_numbers = given;
			return OK;
		}
		WARN_PRINT("The lengths of this line changed after set_numbers(), so its own numbers are used.");
		has_given = false;
	}
	ERR_FAIL_COND_V_MSG(!score, ERR_UNCONFIGURED, "This line has no sounds and no numbers.");
	_predict(score, r_numbers, p_starts);

	// The same line once more with the second sounds, and as much of it as wanted
	bool mixed = false;
	for (int i = 0; i < sounds.size(); i++) {
		mixed = mixed || (!sounds[i]->mix_with.empty() && sounds[i]->knobs[FliteSound::KNOB_MIX] != 0.0f);
	}
	if (!mixed) {
		return OK;
	}
	Array words2 = words.duplicate(true);
	for (int i = 0; i < words2.size(); i++) {
		Dictionary word = words2[i];
		word["sounds"] = Array();
	}
	for (int i = 0; i < sounds.size(); i++) {
		const FliteSound *s = sounds[i].ptr();
		if (s->pause || s->word < 0 || s->word >= words2.size()) {
			continue;
		}
		String name = s->mix_with.empty() ? s->sound : FliteVoice::bare(s->mix_with);
		if (s->vowel) {
			name += itos(s->stress);
		}
		Dictionary word = words2[s->word];
		Array list = word["sounds"];
		list.push_back(name);
	}

	Numbers second;
	{
		cst_utterance *u;
		cst_cg_score *score2;
		{
			MutexLock lock(FliteCommon::text_mutex);
			u = voice->_make_utterance(words2);
			ERR_FAIL_COND_V(!u, ERR_INVALID_DATA);
			score2 = new_cg_score(u);
		}
		const bool same = score2->num_segments == score->num_segments && score2->num_states == score->num_states;
		if (same) {
			_predict(score2, second, p_starts);
		}
		delete_cg_score(score2);
		{
			MutexLock lock(FliteCommon::text_mutex);
			delete_utterance(u);
		}
		ERR_FAIL_COND_V_MSG(!same, OK, "The second sounds of this line don't fit to the first, so they are left out.");
	}

	Vector<float> amount;
	amount.resize(r_numbers.count);
	float *a = amount.ptrw();
	for (int i = 0; i < sounds.size(); i++) {
		for (int j = p_starts[i]; j < p_starts[i + 1]; j++) {
			a[j] = sounds[i]->mix_with.empty() ? 0.0f : sounds[i]->knobs[FliteSound::KNOB_MIX];
		}
	}
	LocalVector<float> work;
	_smooth(a, r_numbers.count, 2, work);
	float *m = r_numbers.mcep.ptrw(), *s = r_numbers.str.ptrw();
	const float *m2 = second.mcep.ptr(), *s2 = second.str.ptr();
	for (int i = 0; i < r_numbers.count; i++) {
		if (a[i] == 0.0f) {
			continue;
		}
		for (int j = i * MCEP; j < (i + 1) * MCEP; j++) {
			m[j] += (m2[j] - m[j]) * a[i];
		}
		for (int j = i * STR; j < (i + 1) * STR; j++) {
			s[j] += (s2[j] - s[j]) * a[i];
		}
	}
	return OK;
}

PoolRealArray FliteLine::get_numbers() {
	PoolRealArray out;
	MutexLock lock(mutex);
	_update_times();
	Numbers n;
	if (_get_raw(n, starts) != OK) {
		return out;
	}
	out.resize(n.count * NUMBERS);
	PoolRealArray::Write w = out.write();
	const float *f0 = n.f0.ptr(), *m = n.mcep.ptr(), *s = n.str.ptr();
	for (int i = 0; i < n.count; i++) {
		real_t *to = &w[i * NUMBERS];
		to[0] = f0[i];
		for (int j = 0; j < MCEP; j++) {
			to[1 + j] = m[i * MCEP + j];
		}
		for (int j = 0; j < STR; j++) {
			to[1 + MCEP + j] = s[i * STR + j];
		}
	}
	return out;
}

void FliteLine::set_numbers(const PoolRealArray &p_numbers) {
	const int count = p_numbers.size() / NUMBERS;
	ERR_FAIL_COND_MSG(p_numbers.size() % NUMBERS != 0, "There are 31 numbers for each frame.");
	ERR_FAIL_COND(voice.is_null());
	MutexLock lock(mutex);
	if (!score) {
		// A line of numbers alone: one long sound, for the knobs
		if (sounds.empty()) {
			Ref<FliteSound> s;
			s.instance();
			s->line = this;
			s->vowel = true;
			s->frames.push_back(0);
			sounds.push_back(s);
		}
		sounds.write[0]->frames.write[0] = count;
		_changed_times();
	}
	_update_times();
	ERR_FAIL_COND_MSG(count != starts[sounds.size()], "This line has " + itos(starts[sounds.size()]) + " frames.");
	given.resize(count);
	PoolRealArray::Read r = p_numbers.read();
	float *f0 = given.f0.ptrw(), *m = given.mcep.ptrw(), *s = given.str.ptrw();
	for (int i = 0; i < count; i++) {
		const real_t *from = &r[i * NUMBERS];
		f0[i] = from[0];
		for (int j = 0; j < MCEP; j++) {
			m[i * MCEP + j] = from[1 + j];
		}
		for (int j = 0; j < STR; j++) {
			s[i * STR + j] = from[1 + MCEP + j];
		}
	}
	has_given = true;
}

// ---------------------------------------------------------------- filters for the finished audio

typedef LocalVector<float> Samples;

// 1 / how loud the loud parts are
static float _level(const Samples &p_x) {
	LocalVector<float> parts;
	for (uint32_t i = 0; i + 400 <= p_x.size(); i += 400) {
		float sum = 0.0f;
		for (int j = 0; j < 400; j++) {
			sum += p_x[i + j] * p_x[i + j];
		}
		parts.push_back(Math::sqrt(sum / 400.0f));
	}
	if (parts.empty()) {
		return 1.0f / 5000.0f;
	}
	parts.sort();
	return 1.0f / MAX(1.0f, parts[(uint32_t)(parts.size() * 0.85f)]);
}

static void _biquad(Samples &p_x, int p_kind, float p_hz, float p_q, float p_rate) {
	const float w = 2.0f * (float)Math_PI * CLAMP(p_hz, 10.0f, p_rate * 0.49f) / p_rate;
	const float c = Math::cos(w), a = Math::sin(w) / (2.0f * MAX(p_q, 0.05f)), n = 1.0f / (1.0f + a);
	float b0, b1, b2;
	if (p_kind == 0) { // low
		b0 = b2 = (1.0f - c) * 0.5f * n;
		b1 = (1.0f - c) * n;
	} else if (p_kind == 1) { // high
		b0 = b2 = (1.0f + c) * 0.5f * n;
		b1 = -(1.0f + c) * n;
	} else { // band
		b0 = a * n;
		b1 = 0.0f;
		b2 = -a * n;
	}
	const float a1 = -2.0f * c * n, a2 = (1.0f - a) * n;
	float x1 = 0.0f, x2 = 0.0f, y1 = 0.0f, y2 = 0.0f;
	for (uint32_t i = 0; i < p_x.size(); i++) {
		const float s = p_x[i];
		const float y = b0 * s + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
		x2 = x1;
		x1 = s;
		y2 = y1;
		y1 = y;
		p_x[i] = y;
	}
}

static void _lengthen(Samples &p_x, float p_seconds, float p_rate) {
	const uint32_t old = p_x.size();
	p_x.resize(old + (uint32_t)(CLAMP(p_seconds, 0.0f, 10.0f) * p_rate));
	for (uint32_t i = old; i < p_x.size(); i++) {
		p_x[i] = 0.0f;
	}
}

static float _dull(float p_hz, float p_rate) {
	return 1.0f - Math::exp(-2.0f * (float)Math_PI * p_hz / p_rate);
}

static void _echo(Samples &p_x, float p_ms, float p_back, float p_dull, float p_tail, float p_rate) {
	const uint32_t d = MAX(1, (int)(p_ms * p_rate / 1000.0f));
	const float k = _dull(p_dull, p_rate);
	float low = 0.0f;
	_lengthen(p_x, p_tail, p_rate);
	for (uint32_t i = d; i < p_x.size(); i++) {
		low += k * (p_x[i - d] - low);
		p_x[i] += low * p_back;
	}
}

static void _room(Samples &p_x, float p_seconds, float p_wet, float p_dull, float p_rate) {
	static const float combs[4] = { 29.7f, 37.1f, 41.1f, 43.7f };
	static const float passes[2] = { 5.0f, 1.7f };
	const float seconds = MAX(p_seconds, 0.05f), k = _dull(p_dull, p_rate);
	_lengthen(p_x, seconds, p_rate);
	Samples out, buffer;
	out.resize(p_x.size());
	for (uint32_t i = 0; i < out.size(); i++) {
		out[i] = 0.0f;
	}
	for (int c = 0; c < 4; c++) {
		buffer.clear();
		_lengthen(buffer, (int)(combs[c] * p_rate / 1000.0f) / p_rate + 0.1f / p_rate, p_rate);
		const float g = Math::pow(10.0f, -3.0f * combs[c] / 1000.0f / seconds);
		float low = 0.0f;
		uint32_t p = 0;
		for (uint32_t i = 0; i < p_x.size(); i++) {
			const float y = buffer[p];
			low += k * (y - low);
			buffer[p] = p_x[i] + low * g;
			out[i] += y * 0.25f;
			p = p + 1 == buffer.size() ? 0 : p + 1;
		}
	}
	for (int c = 0; c < 2; c++) {
		buffer.clear();
		_lengthen(buffer, (int)(passes[c] * p_rate / 1000.0f) / p_rate + 0.1f / p_rate, p_rate);
		uint32_t p = 0;
		for (uint32_t i = 0; i < out.size(); i++) {
			const float y = buffer[p] - 0.7f * out[i];
			buffer[p] = out[i] + 0.7f * y;
			out[i] = y;
			p = p + 1 == buffer.size() ? 0 : p + 1;
		}
	}
	for (uint32_t i = 0; i < p_x.size(); i++) {
		p_x[i] = p_x[i] * (1.0f - 0.4f * p_wet) + out[i] * p_wet;
	}
}

static void _filter(Samples &p_x, const Array &p_filter, float p_rate) {
	ERR_FAIL_COND_MSG(p_filter.empty(), "A filter is an array: its name, then its numbers.");
	const String name = p_filter[0];
	float v[4];
	const int n = MIN(p_filter.size() - 1, 4);
	for (int i = 0; i < n; i++) {
		v[i] = p_filter[i + 1];
	}
#define NUMBER(m_index, m_default) (n > m_index ? v[m_index] : m_default)
	if (name == "low") {
		_biquad(p_x, 0, NUMBER(0, 3000.0f), NUMBER(1, 0.707f), p_rate);
	} else if (name == "high") {
		_biquad(p_x, 1, NUMBER(0, 300.0f), NUMBER(1, 0.707f), p_rate);
	} else if (name == "band") {
		_biquad(p_x, 2, NUMBER(0, 1600.0f), NUMBER(1, 0.707f), p_rate);
	} else if (name == "drive") {
		const float k = MAX(NUMBER(0, 1.5f), 0.01f), level = _level(p_x);
		const float in = level * k, out = 1.0f / (Math::tanh(k) * level);
		for (uint32_t i = 0; i < p_x.size(); i++) {
			p_x[i] = Math::tanh(p_x[i] * in) * out;
		}
	} else if (name == "echo") {
		_echo(p_x, NUMBER(0, 260.0f), CLAMP(NUMBER(1, 0.4f), -0.95f, 0.95f), NUMBER(2, 3000.0f), NUMBER(3, 1.2f), p_rate);
	} else if (name == "room") {
		_room(p_x, NUMBER(0, 1.0f), NUMBER(1, 0.4f), NUMBER(2, 2500.0f), p_rate);
	} else {
		ERR_PRINT("There is no filter \"" + name + "\".");
	}
#undef NUMBER
}

// ---------------------------------------------------------------- numbers -> audio

// The same timbre for another size of the mouth: a mel-cepstrum on another scale.
static void _resize_mouth(float *p_m, float p_a) {
	float g[MCEP] = { 0.0f }, d[MCEP] = { 0.0f };
	const float b = 1.0f - p_a * p_a;
	for (int i = MCEP - 1; i >= 0; i--) {
		d[0] = g[0];
		g[0] = p_m[i] + p_a * d[0];
		d[1] = g[1];
		g[1] = b * d[0] + p_a * d[1];
		for (int j = 2; j < MCEP; j++) {
			d[j] = g[j];
			g[j] = d[j - 1] + p_a * (d[j] - g[j - 1]);
		}
	}
	memcpy(p_m, g, sizeof(g));
}

// Evenly spread from -1 to 1
static float _random(uint32_t &r_seed) {
	r_seed = r_seed * 1664525u + 1013904223u;
	return (int)(r_seed >> 8) * (1.0f / 8388608.0f) - 1.0f;
}

Ref<AudioStreamSample> FliteLine::make(const Array &p_filters) {
	ERR_FAIL_COND_V_MSG(voice.is_null(), Ref<AudioStreamSample>(), "Lines come from FliteVoice.plan().");
	MutexLock lock(mutex);
	_update_times();
	const Vector<int> at = starts;
	const int count = at[sounds.size()];
	ERR_FAIL_COND_V_MSG(count < 2, Ref<AudioStreamSample>(), "There is nothing to say.");

	PoolRealArray nose;
	if (_is_used(FliteSound::KNOB_NASAL)) {
		nose = voice->get_timbre("ng");
	}
	Numbers n;
	if (_get_raw(n, at) != OK) {
		return Ref<AudioStreamSample>();
	}
	float *f0 = n.f0.ptrw(), *mcep = n.mcep.ptrw(), *str = n.str.ptrw();
	const cst_cg_db *db = voice->db;
	const float second = 1.0f / db->frame_advance;
	Vector<float> curve;
	LocalVector<float> work;

	// Pitch in semitones without gaps, and which frames have voice
	LocalVector<float> pitch;
	LocalVector<bool> voiced;
	pitch.resize(count);
	voiced.resize(count);
	const float to_semitones = 12.0f / (float)Math_LN2;
	const float base = to_semitones * Math::log(db->f0_mean);
	{
		int before = -1;
		for (int i = 0; i < count; i++) {
			voiced[i] = f0[i] > 0.0f;
			if (!voiced[i]) {
				continue;
			}
			pitch[i] = to_semitones * Math::log(f0[i]);
			for (int j = before + 1; j < i; j++) {
				pitch[j] = before < 0 ? pitch[i] : pitch[before] + (pitch[i] - pitch[before]) * (j - before) / (i - before);
			}
			before = i;
		}
		for (int j = before + 1; j < count; j++) {
			pitch[j] = before < 0 ? base : pitch[before];
		}
	}

	// steady: a sound that stays the same, instead of leaning towards the ones beside it
	for (int k = 0; k < sounds.size(); k++) {
		const FliteSound *s = sounds[k].ptr();
		const int a = at[k], b = at[k + 1], len = b - a;
		const float steady = s->knobs[FliteSound::KNOB_STEADY];
		if (steady == 0.0f || len <= 7) {
			continue;
		}
		float middle[MCEP] = { 0.0f };
		if (s->timbre.size() == NUMBERS) {
			PoolRealArray::Read r = s->timbre.read();
			for (int j = 0; j < MCEP; j++) {
				middle[j] = r[1 + j];
			}
		} else {
			const int from = a + len / 4, to = a + len / 2;
			for (int i = from; i <= to; i++) {
				for (int j = 0; j < MCEP; j++) {
					middle[j] += mcep[i * MCEP + j] / (to - from + 1);
				}
			}
		}
		for (int i = a; i < b; i++) {
			const float m = steady * MIN(1.0f, MIN((i - a + 1) * 0.25f, (b - i) * 0.25f));
			for (int j = 1; j < MCEP; j++) {
				mcep[i * MCEP + j] += (middle[j] - mcep[i * MCEP + j]) * m;
			}
		}
	}

	// melody, pitch, loud
	if (_is_used(FliteSound::KNOB_MELODY)) {
		_curve(FliteSound::KNOB_MELODY, 5, at, curve);
		for (int i = 0; i < count; i++) {
			pitch[i] = base + (pitch[i] - base) * curve[i];
		}
	}
	if (_is_used(FliteSound::KNOB_PITCH)) {
		_curve(FliteSound::KNOB_PITCH, 6, at, curve);
		for (int i = 0; i < count; i++) {
			pitch[i] += curve[i];
		}
	}
	if (_is_used(FliteSound::KNOB_LOUD)) {
		_curve(FliteSound::KNOB_LOUD, 2, at, curve);
		for (int i = 0; i < count; i++) {
			mcep[i * MCEP] += curve[i];
		}
	}

	for (int k = 0; k < sounds.size(); k++) {
		const FliteSound *s = sounds[k].ptr();
		const int a = at[k], b = at[k + 1], len = b - a;
		// closed: silence before the release of a t or k, and a clear release
		const float closed = s->knobs[FliteSound::KNOB_CLOSED];
		if (closed > 0.0f && len > 5) {
			const int open = a + _part_frames(s, 0);
			for (int i = a + 1; i < open - 1; i++) {
				mcep[i * MCEP] -= 2.6f * closed;
			}
			for (int i = open; i < MIN(b, open + 4); i++) {
				mcep[i * MCEP] += 0.55f * closed;
			}
		}
		// flutter: the tongue closes shortly, once in a short sound and again and again in a long one
		const float flutter = s->knobs[FliteSound::KNOB_FLUTTER];
		if (flutter > 0.0f) {
			const bool once = len <= 12;
			for (int i = a; i < b; i++) {
				voiced[i] = true;
				mcep[i * MCEP] += (once ? 0.4f : 0.7f) * flutter;
			}
			static const float depth[3] = { 0.9f, 1.6f, 0.9f };
			for (int d = once ? a + MAX(2, len / 2 - 1) : a + 3; d < (once ? b : b - 4); d += once ? len : 7) {
				for (int o = 0; o < 3; o++) {
					if (d + o - 1 >= a && d + o - 1 < b) {
						mcep[(d + o - 1) * MCEP] -= depth[o] * flutter;
					}
				}
			}
		}
	}

	// clarity: mumbling runs the sounds together, crisp speech pulls them apart
	if (_is_used(FliteSound::KNOB_CLARITY)) {
		_curve(FliteSound::KNOB_CLARITY, 5, at, curve);
		LocalVector<float> soft;
		soft.resize(count);
		for (int j = 1; j < MCEP; j++) {
			for (int i = 0; i < count; i++) {
				soft[i] = mcep[i * MCEP + j];
			}
			_smooth(soft.ptr(), count, 7, work);
			_smooth(soft.ptr(), count, 5, work);
			for (int i = 0; i < count; i++) {
				const float c = curve[i];
				float &m = mcep[i * MCEP + j];
				m += (m - soft[i]) * c * (c > 0.0f ? 0.55f : 0.85f);
			}
		}
	}

	if (nose.size() == NUMBERS) {
		LocalVector<float> open;
		open.resize(count);
		for (int k = 0; k < sounds.size(); k++) {
			for (int i = at[k]; i < at[k + 1]; i++) {
				open[i] = sounds[k]->vowel ? 1.0f : 0.0f;
			}
		}
		_smooth(open.ptr(), count, 5, work);
		_curve(FliteSound::KNOB_NASAL, 5, at, curve);
		PoolRealArray::Read r = nose.read();
		for (int i = 0; i < count; i++) {
			const float m = open[i] * curve[i] * 0.5f;
			for (int j = 1; j < MCEP; j++) {
				mcep[i * MCEP + j] += (r[1 + j] - mcep[i * MCEP + j]) * m;
			}
		}
	}

	// shake, rasp, bright, breath
	uint32_t random = (uint32_t)seed * 2654435761u + 7u;
	if (_is_used(FliteSound::KNOB_SHAKE)) {
		_curve(FliteSound::KNOB_SHAKE, 5, at, curve);
		const float turn = 2.0f * (float)Math_PI;
		for (int i = 0; i < count; i++) {
			const float t = i / second;
			pitch[i] += curve[i] * Math::sin(turn * 6.3f * t + 1.5f * Math::sin(turn * 1.1f * t));
			mcep[i * MCEP] += 0.25f * curve[i] * Math::sin(turn * 6.3f * t + 0.7f);
		}
	}
	Vector<float> rasp;
	if (_is_used(FliteSound::KNOB_RASP)) {
		// uneven pulses, and every other one weaker
		_curve(FliteSound::KNOB_RASP, 5, at, rasp);
		float rough = 0.0f;
		for (int i = 0; i < count; i++) {
			if (rasp[i] == 0.0f || !voiced[i]) {
				continue;
			}
			const float bell = (_random(random) + _random(random) + _random(random)) * 0.5f;
			rough = 0.6f * rough + bell;
			pitch[i] += rasp[i] * (1.3f * rough + 0.8f * _random(random));
			mcep[i * MCEP] += rasp[i] * (0.45f * Math::sin(2.0f * (float)Math_PI * (62.0f * i / second + 0.4f * rough)) - 0.1f);
		}
	}
	if (_is_used(FliteSound::KNOB_BRIGHT)) {
		_curve(FliteSound::KNOB_BRIGHT, 5, at, curve);
		for (int i = 0; i < count; i++) {
			mcep[i * MCEP + 1] -= 0.45f * curve[i];
			mcep[i * MCEP] += 0.12f * curve[i];
		}
	}
	if (_is_used(FliteSound::KNOB_BREATH) || rasp.size()) {
		_curve(FliteSound::KNOB_BREATH, 0, at, curve);
		float *breath = curve.ptrw();
		// 1 is a whisper: no voice at all, and it sounds a little darker
		LocalVector<float> whisper;
		whisper.resize(count);
		for (int i = 0; i < count; i++) {
			whisper[i] = breath[i] >= 1.0f ? 1.0f : 0.0f;
		}
		_smooth(whisper.ptr(), count, 4, work);
		_smooth(breath, count, 5, work);
		for (int i = 0; i < count; i++) {
			const bool silent = whisper[i] >= 0.5f;
			const float airy = 1.0f - (1.0f - MIN(1.0f, breath[i])) * (1.0f - whisper[i]) * (rasp.size() ? 1.0f - 0.3f * rasp[i] : 1.0f);
			for (int j = 0; j < STR; j++) {
				float &s = str[i * STR + j];
				s = silent ? 0.0f : CLAMP(CLAMP(s, 0.0f, 1.0f) * (1.0f - airy * (0.35f + 0.65f * j / 4.0f)), 0.0f, 1.0f);
			}
			if (silent) {
				voiced[i] = false;
				mcep[i * MCEP + 1] -= 0.35f;
				mcep[i * MCEP] -= 0.3f;
			}
		}
	} else {
		for (int i = 0; i < count * STR; i++) {
			str[i] = CLAMP(str[i], 0.0f, 1.0f);
		}
	}

	// size: the filter works with one for the whole line, the most frequent. Others are
	// worked into the timbre
	float size = 0.0f;
	if (_is_used(FliteSound::KNOB_SIZE)) {
		int most = 0;
		for (int k = 0; k < sounds.size(); k++) {
			const float own = sounds[k]->knobs[FliteSound::KNOB_SIZE];
			int frames = 0;
			for (int l = 0; l < sounds.size(); l++) {
				frames += sounds[l]->knobs[FliteSound::KNOB_SIZE] == own ? at[l + 1] - at[l] : 0;
			}
			if (frames > most) {
				most = frames;
				size = own;
			}
		}
	}
	const float alpha = CLAMP(db->mlsa_alpha + 0.1f * size, 0.05f, 0.8f);
	if (_is_used(FliteSound::KNOB_SIZE)) {
		_curve(FliteSound::KNOB_SIZE, 5, at, curve);
		for (int i = 0; i < count; i++) {
			const float own = CLAMP(db->mlsa_alpha + 0.1f * curve[i], 0.05f, 0.8f);
			if (Math::abs(own - alpha) > 0.0005f) {
				_resize_mouth(&mcep[i * MCEP], (alpha - own) / (1.0f - alpha * own));
			}
		}
	}

	Vector<float> whistle;
	if (_is_used(FliteSound::KNOB_WHISTLE)) {
		_curve(FliteSound::KNOB_WHISTLE, 5, at, whistle);
		for (int i = 0; i < count; i++) {
			// only some breath stays of the voice
			const float w = CLAMP(whistle[i], 0.0f, 1.0f);
			whistle.write[i] = w;
			for (int j = 0; j < STR; j++) {
				str[i * STR + j] *= 1.0f - w;
			}
			mcep[i * MCEP] -= 2.0f * w;
		}
	}

	Samples out;
	{
		const float *loud = nullptr;
		if (whistle.size()) {
			_curve(FliteSound::KNOB_LOUD, 5, at, curve);
			loud = curve.ptr();
		}
		cst_vocoder *v = new_vocoder(db, alpha, (uint32_t)seed);
		float frame[CST_VOCODER_MAX_FRAME];
		float phase = 0.0f, tone = 0.0f, amount = 0.0f;
		uint32_t written = 0;
		for (int i = 0; i < count; i++) {
			const float hz = Math::exp(pitch[i] / to_semitones);
			const int got = vocoder_frame(v, voiced[i] ? CLAMP(hz, 50.0f, 700.0f) : 0.0f, &mcep[i * MCEP], &str[i * STR], frame);
			if (got && out.size() == 0) {
				out.resize(got * (count - 1));
			}
			if (whistle.size()) {
				// three octaves above the voice
				const float next_tone = MIN(hz * 8.0f, 0.45f * db->sample_rate) / db->sample_rate;
				const float next_amount = 5000.0f * whistle[i] * Math::exp(loud[i]);
				for (int j = 0; j < got; j++) {
					const float x = (float)j / got;
					phase += tone + (next_tone - tone) * x;
					phase -= (int)phase;
					frame[j] += (amount + (next_amount - amount) * x) * Math::sin(2.0f * (float)Math_PI * phase);
				}
				tone = next_tone;
				amount = next_amount;
			}
			if (got) {
				memcpy(&out[written], frame, sizeof(float) * got);
				written += got;
			}
		}
		delete_vocoder(v);
	}

	for (int i = 0; i < p_filters.size(); i++) {
		_filter(out, p_filters[i], db->sample_rate);
	}

	// Too loud for 16 bits: make all of it quieter, so that it isn't cut off
	float peak = 0.0f;
	for (uint32_t i = 0; i < out.size(); i++) {
		peak = MAX(peak, Math::abs(out[i]));
	}
	const float gain = peak > 32000.0f ? 32000.0f / peak : 1.0f;
	PoolVector<uint8_t> data;
	data.resize(out.size() * 2);
	{
		PoolVector<uint8_t>::Write w = data.write();
		for (uint32_t i = 0; i < out.size(); i++) {
			encode_uint16((uint16_t)(int16_t)(out[i] * gain), &w[i * 2]);
		}
	}
	Ref<AudioStreamSample> sample;
	sample.instance();
	sample->set_format(AudioStreamSample::FORMAT_16_BITS);
	sample->set_loop_mode(AudioStreamSample::LOOP_DISABLED);
	sample->set_stereo(false);
	sample->set_mix_rate(db->sample_rate);
	sample->set_data(data);
	return sample;
}

FliteLine::~FliteLine() {
	for (int i = 0; i < sounds.size(); i++) {
		sounds.write[i]->line = nullptr;
	}
	delete_cg_score(score);
	if (utterance) {
		delete_utterance(utterance);
	}
}

void FliteLine::_bind_methods() {
	ClassDB::bind_method(D_METHOD("get_sounds"), &FliteLine::get_sounds);
	ClassDB::bind_method(D_METHOD("set_sounds", "sounds"), &FliteLine::set_sounds);
	ClassDB::bind_method(D_METHOD("get_words"), &FliteLine::get_words);
	ClassDB::bind_method(D_METHOD("get_frame_count"), &FliteLine::get_frame_count);
	ClassDB::bind_method(D_METHOD("get_length"), &FliteLine::get_length);
	ClassDB::bind_method(D_METHOD("set_seed", "seed"), &FliteLine::set_seed);
	ClassDB::bind_method(D_METHOD("get_seed"), &FliteLine::get_seed);
	ClassDB::bind_method(D_METHOD("add", "knob", "amount", "from", "to"), &FliteLine::add, DEFVAL(0), DEFVAL(-1));
	ClassDB::bind_method(D_METHOD("multiply", "knob", "amount", "from", "to"), &FliteLine::multiply, DEFVAL(0), DEFVAL(-1));
	ClassDB::bind_method(D_METHOD("bend", "knob", "from", "to", "values"), &FliteLine::bend);
	ClassDB::bind_method(D_METHOD("clear_bends"), &FliteLine::clear_bends);
	ClassDB::bind_method(D_METHOD("get_numbers"), &FliteLine::get_numbers);
	ClassDB::bind_method(D_METHOD("set_numbers", "numbers"), &FliteLine::set_numbers);
	ClassDB::bind_method(D_METHOD("make", "filters"), &FliteLine::make, DEFVAL(Array()));

	ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "sounds", PROPERTY_HINT_NONE, "", PROPERTY_USAGE_EDITOR), "set_sounds", "get_sounds");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "seed"), "set_seed", "get_seed");
}
