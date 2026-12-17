# Decode-only MP3 helper wire unit tests

```sh
c++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -I. tests/desktop/mp3_preview_worker_wire_test.cpp -o /tmp/vg-mp3-worker-wire
/tmp/vg-mp3-worker-wire
```

This is a standalone product-contract slice, not a decoder or process runner. It
cannot accept the proof protocol's command modes. Request bounds are 12 bytes to
16 MiB. A reply is one fixed-size packet with the current request ID, exact
parent-probed metadata and finite bounded wave extrema. The parent must still
prove full delivery, EOF plus successful positive reaping, same selected source
and live UI generation before returning any preview. Helper identity, isolated
process ownership, descriptor transfer, codec and deadline are separate gates.
