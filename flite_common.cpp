#include "flite_common.h"

#include "core/io/marshalls.h"
#include "core/os/file_access.h"

extern "C" {
#include "flite/cst_cg.h"
#include "flite/cst_regex.h"
void usenglish_init(cst_voice *v);
cst_lexicon *cmulex_init(void);
}

namespace FliteCommon {

Mutex text_mutex;

static const cst_lexicon *_setup() {
	static const cst_lexicon *lexicon = nullptr;
	MutexLock lock(text_mutex);
	if (!lexicon) {
		cst_regex_init();
		lexicon = cmulex_init();
	}
	return lexicon;
}

// A voice's file, or all of it in memory. All who have the same voice in memory share it.
struct VoiceFile {
	FileAccess *file = nullptr;
	Mutex mutex; // one thread may read words while another reads numbers
	uint8_t *all = nullptr;
	String path;
	uint64_t modified = 0;
	int users = 1;

	~VoiceFile() {
		if (file) {
			memdelete(file);
		}
		if (all) {
			memfree(all);
		}
	}
};

static Mutex shared_mutex; // never lock text_mutex while holding this one
static Vector<VoiceFile *> shared;

static int _fetch(void *p_from, unsigned int p_at, void *p_to, unsigned int p_bytes) {
	VoiceFile *v = (VoiceFile *)p_from;
	MutexLock lock(v->mutex);
	v->file->seek(p_at);
	return v->file->get_buffer((uint8_t *)p_to, p_bytes) == p_bytes;
}

static void _unuse(void *p_from) {
	VoiceFile *v = (VoiceFile *)p_from;
	MutexLock lock(shared_mutex);
	if (--v->users == 0) {
		shared.erase(v);
		memdelete(v);
	}
}

// Calls _unuse() when the voice is deleted, also if this fails.
static cst_voice *_use(VoiceFile *p_from, const Vector<unsigned int> &p_words, const cst_lexicon *p_lexicon) {
	cst_cg_source source;
	source.all = p_from->all;
	source.fetch = _fetch;
	source.close = _unuse;
	source.from = p_from;
	return cst_cg_use_voice(p_words.ptr(), source, usenglish_init, p_lexicon);
}

static cst_voice *_use_shared(FileAccess *p_file, uint32_t p_bytes, const String &p_path, const Vector<unsigned int> &p_words, const cst_lexicon *p_lexicon) {
	const uint64_t modified = FileAccess::get_modified_time(p_path);
	MutexLock lock(shared_mutex);
	for (int i = 0; i < shared.size(); i++) {
		if (shared[i]->path == p_path && shared[i]->modified == modified) {
			shared[i]->users++;
			return _use(shared[i], p_words, p_lexicon);
		}
	}
	VoiceFile *v = memnew(VoiceFile);
	v->path = p_path;
	v->modified = modified;
	v->all = (uint8_t *)memalloc(p_bytes);
	p_file->seek(0);
	p_file->get_buffer(v->all, p_bytes);
	cst_voice *voice = _use(v, p_words, p_lexicon);
	if (voice) {
#ifdef BIG_ENDIAN_ENABLED
		cst_cg_swap_trees(val_cg_db(feat_val(voice->features, "cg_db")), v->all);
#endif
		shared.push_back(v);
	}
	return voice;
}

cst_voice *open_voice(const String &p_path, bool p_stream) {
	const cst_lexicon *lexicon = _setup();
	FileAccessRef f = FileAccess::open(p_path, FileAccess::READ);
	ERR_FAIL_COND_V_MSG(!f, nullptr, "Flite: cannot open the voice " + p_path + ".");

	unsigned int header[CST_CG_HEADER_WORDS];
	for (int i = 0; i < CST_CG_HEADER_WORDS; i++) {
		header[i] = f->get_32();
	}
	unsigned int num_words = 0;
	unsigned int bytes = 0;
	const int version = cst_cg_header(header, &num_words, &bytes);
	ERR_FAIL_COND_V_MSG(version == 0, nullptr, "Flite: not a .voice8 file: " + p_path + ".");
	ERR_FAIL_COND_V_MSG(version != CST_CG_VERSION, nullptr, vformat("Flite: %s is version %d of the voice format, this engine reads version %d. Make it again with the tools/make_voice8.py that came with the module.", p_path, version, CST_CG_VERSION));
	ERR_FAIL_COND_V_MSG(f->get_len() < bytes, nullptr, "Flite: a part of the voice is missing: " + p_path + ".");

	Vector<unsigned int> words; // only while opening
	words.resize(num_words);
	f->seek(0);
	f->get_buffer((uint8_t *)words.ptrw(), num_words * 4);
#ifdef BIG_ENDIAN_ENABLED
	for (unsigned int i = 0; i < num_words; i++) {
		words.write[i] = BSWAP32(words[i]);
	}
#endif

	cst_voice *voice;
	if (p_stream) {
		VoiceFile *v = memnew(VoiceFile);
		v->file = f.f;
		f.f = nullptr;
		voice = _use(v, words, lexicon);
	} else {
		voice = _use_shared(f.f, bytes, p_path, words, lexicon);
	}
	ERR_FAIL_COND_V_MSG(!voice, nullptr, "Flite: this voice is broken: " + p_path + ".");
	return voice;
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

} // namespace FliteCommon
