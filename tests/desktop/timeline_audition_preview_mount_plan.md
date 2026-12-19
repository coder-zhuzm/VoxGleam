# Dedicated Timeline audition preview mount

The ordinary desktop and the independent file-only Timeline Preview do not
get playback from this work. The intended mount is an opt-in native macOS 27
Apple Silicon application. Reuse the established linked-edit project entry,
chooser, Editor and project registry, not the rack, audio input, or Analysis
routes. No microphone permission, native input source or fallback device.
The app is an opt-in developer preview, not a signed/released product.

## Source boundary

The audition-preview Workspace worker sends the original checked chooser
Prepared directly to the actual Owner. The Owner adopts once against its own
scope/catalog. It retains typed Wet access and the same stable source stamp
used by split/trim/save/reopen, with a never-reused lease ordinal and a separate
stop state. Reselecting the same source revokes the exact old lease. Choosing
a different source does not stop the first source's lease; Owner retirement
stops all grants without waiting for filesystem work. The completed chooser
does not retire its approved runtime grant.

The projection contains current revision and canonical absolute frame extent.
Preparing and checking authority borrow the actual Editor and selected native
sources under its serial lock. Imported metadata or equal WAV bytes cannot
grant a source. The preview host must inject an exact synchronous transport
fence before editing or replacing the Editor or committing a newly verified
source. None of those intents starts audio.

## Dedicated preview wiring

1. Start in the existing project entry, with no device discovery or open.
2. Use the native source Workspace. Offer inclusive start and exclusive end
   in absolute frames; selecting does not play or seek.
3. Explicit output menu open/refresh is the only inventory action. An explicit
   row authorizes only its checked UID, native rate and stereo endpoint. No
   startup restore, generic audio device manager, input discovery or fallback.
4. The shared project worker runs the Workspace audition session, exact
   output coordinator/Route/Bridge/AUHAL, and existing JUCE audition controls.
   Prepare and Stage stay silent. Only fresh Play reaches the native Unit.
   Pause and end of selection do not rewind.
5. Back, hide or quit first deny audition and synchronously seal its cookie.
   Retain visit/worker/Unit until positive drain. If close is negative, block a
   new visit or normal quit until the exact retained route explicitly retries.
   A JUCE parent/peer watcher plus scoped AppKit will-hide, miniaturize and
   close notifications fence synchronously; the UI later closes only that
   modal. Ordinary focus, chooser sheets and visible occlusion do not count.
   The app has one retained visit; its worker starts only from an explicit
   project command and is separate from every other desktop profile.
6. Verify composition with a fake graph and private synthetic registered PCM24.
   Native SDK compile/link may build the separate production target without
   running or querying it. No packaging or real device claim.

## Fixture

The Linux native host fixture compiles with
-DVOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW=1 -DVG_WRAP_PREAD
and -Wl,--wrap=pread, then runs with a fresh canonical 0700 directory.
Additional assertions use the actual Owner and registered 48 kHz stereo
Wet pairs: cancellation, exact scoped media, byte-level clips and gaps,
same-source renewal, independent revoke and unchanged sources. Also define
-DVG_TEST_MOUNTED_TIMELINE_PREVIEW=1 to run the real app Visit with a fake
native driver and actual process slot. It proves silent entry/selection/stage,
exact stereo samples, Pause, an actual fenced edit, and a synthetic parent-hide
event with a retained failed close; unrelated window hide does not stop it and
show cannot resurrect it. Only an explicit retry releases that close. On macOS keep both
profile/mount defines and omit the Linux linker wrapping flags.

The CMake target is VoxGleamTimelineAuditionPreview with bundle identifier
app.voxgleam.timeline-audition-preview. Opt-in requires
-DVOXGLEAM_BUILD_MAC_TIMELINE_AUDITION_PREVIEW=ON, the pinned JUCE checkout,
-DCMAKE_OSX_ARCHITECTURES=arm64 and -DCMAKE_OSX_DEPLOYMENT_TARGET=27.0,
without other desktop/audio profiles. Native validation here is a compile/link
and plist check only. Physical endpoint enumeration, audible playback, device
changes and actual halt/drain remain a later explicit human acceptance step.

Optional AppKit-only notification canary, on a disposable Apple GUI session:

    xcrun clang++ -std=c++20 -arch arm64 -mmacosx-version-min=27.0 -fobjc-arc -fblocks -I. \
      tests/desktop/timeline_appkit_visibility_canary.mm apps/timeline-audition-preview/mac_visibility.mm \
      -framework AppKit -o /tmp/vg-timeline-visibility-canary

The canary links no JUCE or audio hardware framework, creates two transient
synthetic windows, then posts local AppKit notifications. It checks the exact
miniaturize/app-hide scope and synchronous delivery, plus non-triggering focus,
normal sheet and unrelated window events. An unavailable graphical session
returns 77; treat that as a skip, not a pass.
