#ifndef FLITE_COMMON_H
#define FLITE_COMMON_H

#include "core/os/mutex.h"
#include "core/ustring.h"

struct cst_voice_struct;

namespace FliteCommon {

// Flite's text side (words, dictionary, expressions) has state of its own: only
// one thread at a time. Making numbers and audio doesn't need this.
extern Mutex text_mutex;

// A .voice8 file. p_stream: leave most of it in the file and read that while speaking.
// Otherwise all who open the same voice share it in memory.
cst_voice_struct *open_voice(const String &p_path, bool p_stream);

// Plain letters: quotes, dashes and spaces that Flite doesn't know become ones it does.
CharString to_ascii(const String &p_text);
} // namespace FliteCommon

#endif // FLITE_COMMON_H
