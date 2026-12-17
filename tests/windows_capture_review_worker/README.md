# Optional Windows SDK review worker

No product caller, real permission provider or new audio API is added. The
existing reviewed bridge creates the worker on its own persistent owner.
The native factory enters a balanced MTA only if explicitly enabled and
given an independent authority; the same worker services Review, the
distinct Record action, the exact descriptor guard and the optional
cached-format check. The bridge retains the worker through transport
close. The adapter neither activates a device nor obtains an authorization
from Windows status/HRESULT. A missing authority makes the route inert.

An authority must create a stable immutable Approval from the application's
actual authorized Broker offer. It supplies independent current evidence
for the exact offer+nonce and a policy revision, and must revoke it on
release, cancellation, topology or permission change. This candidate does
not implement a Windows privacy or approval producer. Reviewed Broker
Offers now carry an opaque attempt identity created by the actual Broker,
never reconstructed from a catalog index or from matching nonce values.
Before both Review and the distinct Record, the worker requests a fresh,
non-consuming retained-scope observation and rechecks the independent
policy and approval afterward. The Broker compares the supplied actual
Offer identity and input device generations, caller's owner thread and
both policy revisions, with the issuer policy read outside its lock. The
observation contains no native cookie/pointer or permission and adds no
ability to claim a loan or take ownership. Closing, owner pinning, revoke
and target invalidation make old observations stale; every use takes a
fresh observation and the native handoff independently checks again.

At Start the native Broker always uses its retained GIT cookie, and the
adapter independently compares the delivered actual Offer, port identity,
chosen channel and current relay before binding or initializing.
It does not recover, infer or search for another device. Invalid native
deliveries are retired on the original worker and only acknowledged after
positive close and release. Unknown close stays held.

After bind, the worker accepts only the exact inspected descriptor returned
by the existing SDK guard, including rate, channel mask/count, bits,
block alignment and launch generations. The existing native Port performs
the final fresh same-client check immediately before its Initialize call.
Nothing in this fixture calls Initialize, Start, a default endpoint,
activation, GetBuffer or a microphone permission request.

Portable injected-operations proof:

    c++ -std=c++20 -pthread -Wall -Wextra -Werror -I. tests/windows_capture_review_worker/worker.cpp -o /tmp/vg-win-worker
    /tmp/vg-win-worker

Native MSVC x64 link + synthetic test (source checkout, no desktop app):

    cmake -S tests/windows_capture_review_worker -B build-win-worker -A x64
    cmake --build build-win-worker --config Release
    ctest --test-dir build-win-worker -C Release --output-on-failure

It links the optional SDK worker and checked handoff/descriptor sources.
The fixture uses an injected owner and native Operations; it calls the
SDK factory only in default-disabled or missing-authority configurations.
Real signed/unsigned app policy, trusted per-attempt privacy proof, device
profiles, permissions and physical capture remain unvalidated.
