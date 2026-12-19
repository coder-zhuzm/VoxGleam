# Bounded stereo selection packet fixture

The adapter is a plain callback filler, not an output route. Existing Mac
AUHAL uses two one-channel native float32 output planes; no interleaved
transport or mono fallback is introduced. On a serialized non-callback
owner, bind the canonical immutable rendered stereo PCM24 WAV to its exact
absolute half-open selection, native rate, and non-reused lock-free Play
epoch. Reuse the existing sealed-pair packet primitive for filling both
planes and zeroing partial tails. The internal relative offset is temporary;
the shared external cursor stays absolute, including beyond 2^54.

An eventual reviewed native output path must retain the packed WAV and epoch
until **positive** stop/disposal/drain. Its revocation witness must cover
selection/editor, Wet source proof, visit/stop, this one-shot Play, and the
exact reviewed output endpoint. Retire the epoch immediately on loss of any
authority, and never reuse it. Only a successful final pre-submission check
may publish a tentative next absolute frame. Already queued hardware frames
are outside this contract. The empty final cursor produces only silence;
the route handles positive stop/drain and does not rewind or loop.

From repository root, no device or GUI needed:

    c++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror \
      -I. -Icore/dsp/include tests/playback/timeline_stereo_packet_fixture.cpp \
      -o /tmp/vg-stereo-packet && /tmp/vg-stereo-packet
