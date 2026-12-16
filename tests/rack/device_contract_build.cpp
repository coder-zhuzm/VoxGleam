#include "core/rack/backing_playback.hpp"
#include "core/rack/processor_alignment.hpp"
#include "core/routing/external_stream_sink.hpp"

static_assert(sizeof(voxgleam::rack::RackBackingPlayback) > 0);
static_assert(sizeof(voxgleam::rack::processors::Alignment) > 0);
static_assert(sizeof(voxgleam::routing::external_sink::Sink) > 0);
