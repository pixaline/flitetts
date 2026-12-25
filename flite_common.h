#ifndef FLITE_COMMON_H
#define FLITE_COMMON_H

#include "core/os/mutex.h"
#include "core/pool_vector.h"
#include "core/ustring.h"
#include "scene/resources/audio_stream_sample.h"

struct cst_voice_struct;

// What FliteTTS and FliteVoice share.
namespace FliteCommon {

// Flite's text side (words, dictionary, expressions) has state of its own: only
// one thread at a time. Making numbers and audio doesn't need this.
extern Mutex text_mutex;

void setup();

// A .flitevox file or a compact .voice8 file. p_models: how many of the models of a
// .flitevox file to use, 0 for all. p_stream: leave the numbers of a compact voice in
// its file and read them while speaking. Otherwise all who open the same compact
// voice share it in memory.
cst_voice_struct *open_voice(const String &p_path, int p_models, bool p_eight_bits, bool p_stream);
bool save_voice(const cst_voice_struct *p_voice, const String &p_path);

// Plain letters: quotes, dashes and spaces that Flite doesn't know become ones it does.
CharString to_ascii(const String &p_text);

Ref<AudioStreamSample> make_sample(const PoolVector<uint8_t> &p_data, int p_mix_rate);
} // namespace FliteCommon

#endif // FLITE_COMMON_H
