#include "flite_common.h"

#include "core/io/marshalls.h"
#include "core/os/file_access.h"

extern "C" {
#include "flite/cst_cg.h"
#include "flite/flite.h"
void usenglish_init(cst_voice *v);
cst_lexicon *cmulex_init(void);
extern cst_lang flite_lang_list[20];
}

namespace FliteCommon {

Mutex text_mutex;

void setup() {
	static bool ready = false;
	MutexLock lock(text_mutex);
	if (ready) {
		return;
	}
	ready = true;
	flite_init();
	flite_add_lang("eng", usenglish_init, cmulex_init);
	flite_add_lang("usenglish", usenglish_init, cmulex_init);
	// Fill in the lexicon now, so that nobody does it later beside another thread.
	cmulex_init();
}

static long _read(void *p_from, void *p_to, long p_bytes) {
	return (long)((FileAccess *)p_from)->get_buffer((uint8_t *)p_to, p_bytes);
}

// The data of a compact voice. All who speak with the same file share it, unless it is
// streamed: then its numbers stay in the file.
struct CompactVoice {
	FileAccess *file;
	uint64_t rows; // where they are in the file
	unsigned int *words;
	int num_words;
	String path;
	uint64_t modified;
	int users;
};

static Mutex shared_mutex; // never lock text_mutex while holding this one
static Vector<CompactVoice *> shared;

static int _fetch(void *p_from, long p_at, void *p_to, long p_bytes) {
	CompactVoice *v = (CompactVoice *)p_from;
	v->file->seek(v->rows + p_at);
	return (long)v->file->get_buffer((uint8_t *)p_to, p_bytes) == p_bytes;
}

static void _unuse(void *p_from) {
	CompactVoice *v = (CompactVoice *)p_from;
	MutexLock lock(shared_mutex);
	if (--v->users > 0) {
		return;
	}
	shared.erase(v);
	if (v->file) {
		memdelete(v->file);
	}
	memfree(v->words);
	memdelete(v);
}

// Takes the file if it is streamed.
static CompactVoice *_read_compact(FileAccess *p_file, bool p_stream) {
	uint8_t raw[CST_CG_HEADER_WORDS * 4];
	unsigned int header[CST_CG_HEADER_WORDS];
	int row_bytes = 0;
	int num_words = 0;
	if (p_file->get_buffer(raw, sizeof(raw)) == sizeof(raw)) {
		for (int i = 0; i < CST_CG_HEADER_WORDS; i++) {
			header[i] = decode_uint32(&raw[i * 4]);
		}
		num_words = cst_cg_voice_words(header, &row_bytes);
	}
	if (num_words == 0 || p_file->get_len() < (uint64_t)num_words * 4 + row_bytes) {
		return nullptr;
	}

	const uint32_t bytes = (uint32_t)num_words * 4;
	unsigned int *words = (unsigned int *)memalloc(bytes + (p_stream ? 0 : row_bytes));
	if (!words) {
		return nullptr;
	}
	p_file->seek(0);
	p_file->get_buffer((uint8_t *)words, bytes + (p_stream ? 0 : row_bytes));
#ifdef BIG_ENDIAN_ENABLED
	for (int i = 0; i < num_words; i++) {
		words[i] = BSWAP32(words[i]);
	}
#endif
	CompactVoice *v = memnew(CompactVoice);
	v->file = p_stream ? p_file : nullptr;
	v->rows = bytes;
	v->words = words;
	v->num_words = num_words;
	v->modified = 0;
	v->users = 1;
	return v;
}

// Takes the file.
static cst_voice *_open_compact(FileAccess *p_file, const String &p_path, bool p_stream) {
	CompactVoice *v = nullptr;
	if (p_stream) {
		v = _read_compact(p_file, true);
		if (!v) {
			memdelete(p_file);
		}
	} else {
		const uint64_t modified = FileAccess::get_modified_time(p_path);
		MutexLock lock(shared_mutex);
		for (int i = 0; i < shared.size(); i++) {
			if (shared[i]->path == p_path && shared[i]->modified == modified) {
				v = shared[i];
				v->users++;
				break;
			}
		}
		if (!v) {
			v = _read_compact(p_file, false);
			if (v) {
				v->path = p_path;
				v->modified = modified;
				shared.push_back(v);
			}
		}
		memdelete(p_file);
	}
	if (!v) {
		return nullptr;
	}
	// Calls _unuse() when the voice is deleted, also if this fails.
	return cst_cg_use_voice(v->words, p_stream ? nullptr : (const unsigned char *)(v->words + v->num_words), _fetch, _unuse, v, flite_lang_list);
}

cst_voice *open_voice(const String &p_path, int p_models, bool p_eight_bits, bool p_stream) {
	setup();
	FileAccess *f = FileAccess::open(p_path, FileAccess::READ);
	ERR_FAIL_COND_V_MSG(!f, nullptr, "Flite: cannot open the voice " + p_path + ".");

	uint8_t start[4] = { 0, 0, 0, 0 };
	f->get_buffer(start, 4);
	f->seek(0);
	cst_voice *voice;
	if (start[0] == 'F' && start[1] == 'L' && start[2] == 'I' && start[3] == 'T') {
		voice = _open_compact(f, p_path, p_stream);
	} else {
		voice = cst_cg_read_voice(_read, f, flite_lang_list, p_models, p_eight_bits);
		memdelete(f);
	}
	ERR_FAIL_COND_V_MSG(!voice, nullptr, "Flite: not a voice that can be used: " + p_path + ".");
	return voice;
}

static int _write(void *p_to, const void *p_from, long p_bytes) {
	FileAccess *f = (FileAccess *)p_to;
	f->store_buffer((const uint8_t *)p_from, p_bytes);
	return f->get_error() == OK;
}

bool save_voice(const cst_voice *p_voice, const String &p_path) {
	FileAccess *f = FileAccess::open(p_path, FileAccess::WRITE);
	ERR_FAIL_COND_V_MSG(!f, false, "Flite: cannot write " + p_path + ".");
	const bool ok = cst_cg_write_voice(p_voice, _write, f);
	memdelete(f);
	return ok;
}

CharString to_ascii(const String &p_text) {
	String out = p_text;
	for (int i = 0; i < out.length(); i++) {
		const CharType c = out[i];
		if (c < 128) {
			continue;
		}
		CharType to = ' ';
		if (c == 0x2018 || c == 0x2019 || c == 0x02bc || c == 0x00b4) {
			to = '\'';
		} else if (c == 0x201c || c == 0x201d || c == 0x00ab || c == 0x00bb) {
			to = '"';
		} else if (c == 0x2026) {
			to = '.';
		} else if (c == 0x2013 || c == 0x2014) {
			to = ',';
		}
		out[i] = to;
	}
	return out.ascii();
}

Ref<AudioStreamSample> make_sample(const PoolVector<uint8_t> &p_data, int p_mix_rate) {
	Ref<AudioStreamSample> sample;
	sample.instance();
	sample->set_format(AudioStreamSample::FORMAT_16_BITS);
	sample->set_loop_mode(AudioStreamSample::LOOP_DISABLED);
	sample->set_stereo(false);
	sample->set_mix_rate(p_mix_rate);
	sample->set_data(p_data);
	return sample;
}

} // namespace FliteCommon
