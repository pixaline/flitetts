/* register_types.cpp */

#include "register_types.h"

#include "core/class_db.h"
#include "flite_voice.h"

void register_flitetts_types() {
	ClassDB::register_class<FliteVoice>();
	ClassDB::register_class<FliteLine>();
	ClassDB::register_class<FliteSound>();
}

void unregister_flitetts_types() {
}
