#include "flitetts.h"

#include "core/io/marshalls.h"
#include "flite_common.h"

#include "flite/flite.h"
#include "flite_addons.h"

bool FliteTTS::_add_voice(const String &p_id, cst_voice *p_voice) {
	if (!p_voice) {
		return false;
	}
	MutexLock lock(FliteCommon::text_mutex);
	if (voices.has(p_id)) {
		delete_voice(voices[p_id]);
	}
	voices[p_id] = p_voice;
	return true;
}

cst_voice *FliteTTS::_get_voice(const String &p_id) const {
	const Map<String, cst_voice *>::Element *E = voices.find(p_id);
	return E ? E->get() : nullptr;
}

bool FliteTTS::load_voice(const String &p_id, const String &p_res_path, int p_models) {
	return _add_voice(p_id, FliteCommon::open_voice(p_res_path, p_models, false, false));
}

float FliteTTS::get_tts_length(const String &p_voice, const String &p_text) {
	MutexLock lock(FliteCommon::text_mutex);
	cst_voice *voice = _get_voice(p_voice);
	return voice ? flite_ssml_text_length(FliteCommon::to_ascii(p_text).get_data(), voice) : 0.0f;
}

Ref<AudioStreamSample> FliteTTS::generate_tts(const String &p_voice, const String &p_text) {
	MutexLock lock(FliteCommon::text_mutex);
	cst_voice *voice = _get_voice(p_voice);
	if (!voice) {
		return Ref<AudioStreamSample>();
	}
	cst_wave *wave = flite_ssml_text_to_wave(FliteCommon::to_ascii(p_text).get_data(), voice);
	if (!wave) {
		return Ref<AudioStreamSample>();
	}

	PoolVector<uint8_t> data;
	data.resize(wave->num_samples * 2);
	{
		PoolVector<uint8_t>::Write w = data.write();
		for (int i = 0; i < wave->num_samples; i++) {
			encode_uint16((uint16_t)wave->samples[i], &w[i * 2]);
		}
	}
	const int mix_rate = wave->sample_rate;
	delete_wave(wave);
	return FliteCommon::make_sample(data, mix_rate);
}

// All voices share these words, and each call replaces the ones before.
int FliteTTS::set_lexicon_entries(const String &p_voice, const PoolStringArray &p_entries) {
	MutexLock lock(FliteCommon::text_mutex);
	cst_voice *voice = _get_voice(p_voice);
	if (!voice) {
		return 0;
	}
	cst_lexicon *lex = val_lexicon(feat_val(voice->features, "lexicon"));
	if (!lex) {
		return 0;
	}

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
	return 1;
}

void FliteTTS::_bind_methods() {
	ClassDB::bind_method(D_METHOD("load_voice", "id", "path", "models"), &FliteTTS::load_voice, DEFVAL(0));
	ClassDB::bind_method(D_METHOD("generate_tts", "voice", "text"), &FliteTTS::generate_tts);
	ClassDB::bind_method(D_METHOD("get_tts_length", "voice", "text"), &FliteTTS::get_tts_length);
	ClassDB::bind_method(D_METHOD("set_lexicon_entries", "voice", "entries"), &FliteTTS::set_lexicon_entries);
}

FliteTTS::FliteTTS() {
	FliteCommon::setup();
}

FliteTTS::~FliteTTS() {
	MutexLock lock(FliteCommon::text_mutex);
	for (Map<String, cst_voice *>::Element *E = voices.front(); E; E = E->next()) {
		delete_voice(E->get());
	}
}
