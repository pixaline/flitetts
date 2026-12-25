#ifndef FLITE_TTS_H
#define FLITE_TTS_H

#include "core/map.h"
#include "scene/main/node.h"
#include "scene/resources/audio_stream_sample.h"

struct cst_voice_struct;

// Plain speech with Flite's own markup (SSML). For voices that can be shaped, see FliteVoice.
class FliteTTS : public Node {
	GDCLASS(FliteTTS, Node);

	Map<String, cst_voice_struct *> voices;

	bool _add_voice(const String &p_id, cst_voice_struct *p_voice);
	cst_voice_struct *_get_voice(const String &p_id) const;

protected:
	static void _bind_methods();

public:
	bool load_voice(const String &p_id, const String &p_res_path, int p_models = 0);
	Ref<AudioStreamSample> generate_tts(const String &p_voice, const String &p_text);
	float get_tts_length(const String &p_voice, const String &p_text);
	int set_lexicon_entries(const String &p_voice, const PoolStringArray &p_entries);

	FliteTTS();
	~FliteTTS();
};

#endif // FLITE_TTS_H
