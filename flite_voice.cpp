#include "flite_voice.h"

#include "flite_common.h"

extern "C" {
#include "flite/cst_cg.h"
#include "flite/cst_phoneset.h"
#include "flite/cst_tokenstream.h"
#include "flite/cst_utt_utils.h"
#include "flite/flite.h"
}

Error FliteVoice::_use(cst_voice *p_voice) {
	if (!p_voice) {
		return ERR_CANT_OPEN;
	}
	voice = p_voice;
	db = val_cg_db(feat_val(voice->features, "cg_db"));
	cst_lexicon *own = (cst_lexicon *)memalloc(sizeof(cst_lexicon));
	*own = *val_lexicon(feat_val(voice->features, "lexicon"));
	own->lex_addenda = nullptr;
	feat_set(voice->features, "lexicon", lexicon_val(own));
	lexicon = own;
	return OK;
}

Error FliteVoice::open(const String &p_path, int p_models, bool p_stream) {
	ERR_FAIL_COND_V_MSG(voice, ERR_ALREADY_IN_USE, "This voice is open already, make a new FliteVoice.");
	return _use(FliteCommon::open_voice(p_path, p_models, p_models == 1, p_stream));
}

Error FliteVoice::save(const String &p_path) const {
	ERR_FAIL_COND_V(!voice, ERR_UNCONFIGURED);
	MutexLock lock(mutex);
	return FliteCommon::save_voice(voice, p_path) ? OK : ERR_FILE_CANT_WRITE;
}

String FliteVoice::get_voice_name() const {
	return voice ? String(db->name) : String();
}

String FliteVoice::get_copyright() const {
	return voice ? String(db->copyright) : String();
}

float FliteVoice::get_pitch() const {
	return voice ? db->f0_mean : 0.0f;
}

int FliteVoice::get_mix_rate() const {
	return voice ? db->sample_rate : 0;
}

PoolStringArray FliteVoice::get_sounds() const {
	PoolStringArray out;
	if (voice) {
		for (int i = 0; i < db->num_phones; i++) {
			out.push_back(db->phones[i].name);
		}
	}
	return out;
}

String FliteVoice::bare(const String &p_sound) {
	return p_sound.ends_with("0") || p_sound.ends_with("1") ? p_sound.substr(0, p_sound.length() - 1) : p_sound;
}

bool FliteVoice::_is_sound(const String &p_sound) const {
	const CharString name = bare(p_sound).utf8();
	for (int i = 0; i < db->num_phones; i++) {
		if (strcmp(db->phones[i].name, name.get_data()) == 0) {
			return true;
		}
	}
	return false;
}

bool FliteVoice::is_vowel(const String &p_sound) const {
	if (!voice || !_is_sound(p_sound)) {
		return false;
	}
	const cst_phoneset *ps = val_phoneset(feat_val(voice->features, "phoneset"));
	return strcmp(phone_feature_string(ps, bare(p_sound).utf8().get_data(), "vc"), "+") == 0;
}

void FliteVoice::set_lexicon_entries(const PoolStringArray &p_entries) {
	ERR_FAIL_COND(!voice);
	MutexLock lock(FliteCommon::text_mutex);
	cst_lexicon *lex = (cst_lexicon *)lexicon;
	cst_val *entries = nullptr;
	PoolStringArray::Read r = p_entries.read();
	for (int i = 0; i < p_entries.size(); i++) {
		cst_val *entry = cst_lex_make_entry(lex, r[i].ascii().get_data());
		if (entry) {
			entries = cons_val(entry, entries);
		}
	}
	delete_val(lex->lex_addenda);
	lex->lex_addenda = val_reverse(entries);
}

bool FliteVoice::has_word(const String &p_word) const {
	ERR_FAIL_COND_V(!voice, false);
	MutexLock lock(FliteCommon::text_mutex);
	return in_lex((cst_lexicon *)lexicon, FliteCommon::to_ascii(p_word.to_lower()).get_data(), nullptr, voice->features);
}

// ---------------------------------------------------------------- text -> sounds

static cst_utterance *_run(cst_utterance *u, const char *p_hook, cst_uttfunc p_default) {
	const cst_val *own = feat_val(u->features, p_hook);
	return own ? (*val_uttfunc(own))(u) : p_default(u);
}

Array FliteVoice::read(const String &p_text) const {
	Array out;
	ERR_FAIL_COND_V_MSG(!voice, out, "No voice is open.");
	MutexLock lock(FliteCommon::text_mutex);

	cst_utterance *u = new_utterance();
	utt_init(u, voice);
	cst_relation *tokens = utt_relation_create(u, "Token");
	cst_tokenstream *ts = ts_open_string(FliteCommon::to_ascii(p_text).get_data(),
			get_param_string(voice->features, "text_whitespace", nullptr),
			get_param_string(voice->features, "text_singlecharsymbols", nullptr),
			get_param_string(voice->features, "text_prepunctuation", nullptr),
			get_param_string(voice->features, "text_postpunctuation", nullptr));
	while (ts && !ts_eof(ts)) {
		const char *token = ts_get(ts);
		if (token[0] == '\0') {
			continue;
		}
		cst_item *t = relation_append(tokens, nullptr);
		item_set_string(t, "name", token);
		item_set_string(t, "whitespace", ts->whitespace);
		item_set_string(t, "prepunctuation", ts->prepunctuation);
		item_set_string(t, "punc", ts->postpunctuation);
	}
	if (ts) {
		ts_close(ts);
	}

	_run(u, "textanalysis_func", default_textanalysis);
	_run(u, "pos_tagger_func", default_pos_tagger);
	_run(u, "lexical_insertion_func", default_lexical_insertion);

	int token_index = -1;
	for (cst_item *t = relation_head(tokens); t; t = item_next(t)) {
		token_index++;
		for (cst_item *w = item_daughter(t); w; w = item_next(w)) {
			Array sounds;
			for (cst_item *syl = item_daughter(item_as(w, "SylStructure")); syl; syl = item_next(syl)) {
				const char *stress = item_feat_present(syl, "stress") ? item_feat_string(syl, "stress") : "0";
				for (cst_item *s = item_daughter(syl); s; s = item_next(s)) {
					String sound = item_feat_string(s, "name");
					if (strcmp(ffeature_string(s, "ph_vc"), "+") == 0) {
						sound += stress;
					}
					sounds.push_back(sound);
				}
			}
			if (sounds.empty()) {
				continue;
			}
			Dictionary word;
			word["word"] = String(item_feat_string(w, "name"));
			word["punctuation"] = item_next(w) ? String() : String(item_feat_string(t, "punc"));
			word["token"] = token_index;
			word["sounds"] = sounds;
			out.push_back(word);
		}
	}
	delete_utterance(u);
	return out;
}

// Up to the sounds and pauses with their places in the melody.
cst_utterance *FliteVoice::_make_utterance(const Array &p_words) const {
	cst_utterance *u = new_utterance();
	cst_relation *tokens = utt_relation_create(u, "Token");
	for (int i = 0; i < p_words.size(); i++) {
		const Dictionary word = p_words[i];
		const Array sounds = word.get("sounds", Array());
		String phones;
		for (int j = 0; j < sounds.size(); j++) {
			const String sound = sounds[j];
			if (!_is_sound(sound)) {
				delete_utterance(u);
				ERR_FAIL_V_MSG(nullptr, "This voice has no sound \"" + sound + "\".");
			}
			phones += (j ? " " : "") + sound;
		}
		cst_item *t = relation_append(tokens, nullptr);
		const String name = word.get("word", "word");
		item_set_string(t, "name", FliteCommon::to_ascii(name.empty() ? String("word") : name).get_data());
		item_set_string(t, "whitespace", " ");
		item_set_string(t, "prepunctuation", "");
		item_set_string(t, "punc", FliteCommon::to_ascii(word.get("punctuation", "")).get_data());
		item_set_int(t, "index", i);
		if (!phones.empty()) {
			item_set_string(t, "phones", phones.utf8().get_data());
		}
	}

	utt_init(u, voice);
	_run(u, "textanalysis_func", default_textanalysis);
	_run(u, "pos_tagger_func", default_pos_tagger);
	_run(u, "phrasing_func", default_phrasing);
	_run(u, "lexical_insertion_func", default_lexical_insertion);
	_run(u, "pause_insertion_func", default_pause_insertion);
	_run(u, "intonation_func", cart_intonation);
	if (feat_present(u->features, "postlex_func")) {
		(*val_uttfunc(feat_val(u->features, "postlex_func")))(u);
	}
	return u;
}

Ref<FliteLine> FliteVoice::plan(const Array &p_words) {
	ERR_FAIL_COND_V_MSG(!voice, Ref<FliteLine>(), "No voice is open.");
	MutexLock lock(FliteCommon::text_mutex);
	cst_utterance *u = _make_utterance(p_words);
	if (!u) {
		return Ref<FliteLine>();
	}

	Ref<FliteLine> line;
	line.instance();
	line->voice = Ref<FliteVoice>(this);
	line->words = p_words.duplicate(true);
	line->utterance = u;
	line->score = new_cg_score(u);
	for (int i = 0; i < line->score->num_segments; i++) {
		const cst_cg_segment &g = line->score->segments[i];
		Ref<FliteSound> s;
		s.instance();
		s->line = line.ptr();
		s->index = i;
		s->sound = item_feat_string(g.item, "name");
		s->vowel = g.vowel;
		s->pause = g.pause;
		if (!g.pause) {
			s->word = ffeature_int(g.item, "R:SylStructure.parent.parent.R:Token.parent.index");
			s->stress = ffeature_int(g.item, "R:SylStructure.parent.stress");
		}
		for (int j = 0; j < g.num_states; j++) {
			s->frames.push_back(MAX(1, int(line->score->states[g.first_state + j].duration / db->frame_advance + 0.5f)));
		}
		line->sounds.push_back(s);
	}
	return line;
}

Ref<FliteLine> FliteVoice::create_line() {
	ERR_FAIL_COND_V_MSG(!voice, Ref<FliteLine>(), "No voice is open.");
	Ref<FliteLine> line;
	line.instance();
	line->voice = Ref<FliteVoice>(this);
	return line;
}

PoolRealArray FliteVoice::get_timbre(const String &p_sound) {
	PoolRealArray out;
	ERR_FAIL_COND_V_MSG(!voice, out, "No voice is open.");
	ERR_FAIL_COND_V_MSG(!_is_sound(p_sound), out, "This voice has no sound \"" + p_sound + "\".");
	const String sound = bare(p_sound);
	{
		MutexLock lock(mutex);
		if (timbres.has(sound)) {
			return timbres[sound];
		}
	}

	// The middle of the sound, said alone
	Array sounds;
	if (is_vowel(sound)) {
		sounds.push_back("hh");
		sounds.push_back(sound + "1");
	} else {
		sounds.push_back("ah1");
		sounds.push_back(sound);
		sounds.push_back("ah0");
	}
	Dictionary word;
	word["sounds"] = sounds;
	Array words;
	words.push_back(word);

	Ref<FliteLine> line = plan(words);
	ERR_FAIL_COND_V(line.is_null(), out);
	line->_update_times();
	FliteLine::Numbers n;
	line->_predict(line->score, n, line->starts);
	const int at = (line->starts[2] + line->starts[3]) / 2;
	ERR_FAIL_INDEX_V(at, n.count, out);
	out.resize(FliteLine::NUMBERS);
	{
		PoolRealArray::Write w = out.write();
		w[0] = n.f0[at];
		for (int i = 0; i < CST_CG_MCEP; i++) {
			w[1 + i] = n.mcep[at * CST_CG_MCEP + i];
		}
		for (int i = 0; i < CST_CG_STR; i++) {
			w[1 + CST_CG_MCEP + i] = n.str[at * CST_CG_STR + i];
		}
	}
	MutexLock lock(mutex);
	timbres[sound] = out;
	return out;
}

FliteVoice::~FliteVoice() {
	if (voice) {
		MutexLock lock(FliteCommon::text_mutex);
		delete_voice(voice);
		delete_val(((cst_lexicon *)lexicon)->lex_addenda);
		memfree(lexicon);
	}
}

void FliteVoice::_bind_methods() {
	ClassDB::bind_method(D_METHOD("open", "path", "models", "stream"), &FliteVoice::open, DEFVAL(1), DEFVAL(false));
	ClassDB::bind_method(D_METHOD("is_open"), &FliteVoice::is_open);
	ClassDB::bind_method(D_METHOD("save", "path"), &FliteVoice::save);
	ClassDB::bind_method(D_METHOD("get_voice_name"), &FliteVoice::get_voice_name);
	ClassDB::bind_method(D_METHOD("get_copyright"), &FliteVoice::get_copyright);
	ClassDB::bind_method(D_METHOD("get_pitch"), &FliteVoice::get_pitch);
	ClassDB::bind_method(D_METHOD("get_mix_rate"), &FliteVoice::get_mix_rate);
	ClassDB::bind_method(D_METHOD("get_sounds"), &FliteVoice::get_sounds);
	ClassDB::bind_method(D_METHOD("is_vowel", "sound"), &FliteVoice::is_vowel);
	ClassDB::bind_method(D_METHOD("set_quiet_pauses", "quiet"), &FliteVoice::set_quiet_pauses);
	ClassDB::bind_method(D_METHOD("has_quiet_pauses"), &FliteVoice::has_quiet_pauses);
	ClassDB::bind_method(D_METHOD("set_lexicon_entries", "entries"), &FliteVoice::set_lexicon_entries);
	ClassDB::bind_method(D_METHOD("has_word", "word"), &FliteVoice::has_word);
	ClassDB::bind_method(D_METHOD("read", "text"), &FliteVoice::read);
	ClassDB::bind_method(D_METHOD("plan", "words"), &FliteVoice::plan);
	ClassDB::bind_method(D_METHOD("create_line"), &FliteVoice::create_line);
	ClassDB::bind_method(D_METHOD("get_timbre", "sound"), &FliteVoice::get_timbre);

	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "quiet_pauses"), "set_quiet_pauses", "has_quiet_pauses");
}
