# Private Windows Workbench paired-recording review

The exact-row private device page can explicitly open **双轨录音预览**. This
same-window pane displays the currently selected input and the result of
the existing read-only NTFS folder review. It does not enumerate devices,
ask for a permission, open a stream, grant write access, or record on
opening, on selecting a row, or on closing. **开始录音** has no handler
and remains disabled in this profile.

Configure a separate Windows x64 MSVC developer checkout using the existing
direction-picker/foreground consent and exact-row folder preview flags, plus
`-DVOXGLEAM_ENABLE_WINDOWS_PAIRED_RECEIPT_PREVIEW=ON`. The normal build and
all release configurations stay unchanged. The new flag depends on
`VOXGLEAM_ENABLE_WINDOWS_DESTINATION_READ_REVIEW`, whose existing dependency
checks require the exact-row private target. It adds no capture/writer
source or library to the product.

The pane hides and disables the covered device-page controls and removes
them from the accessibility tree while open. **返回设备页** restores the
controls and moves keyboard focus back to the opener without enumerating
or calling a permission or chooser backend. A late inventory/read-only
review callback can only retire the frozen preview state.

There is no live receipt attachment API in the real profile: the mounted
preview lacks the trusted same-application/endpoint/folder join. Its
neutral empty state does not assert that recording never happened. For
the synthetic fixture only, a separate joined review must match the
presenter's exact app/user/window/policy, selected device/channel, format
review, and chosen final leaf, and the mounted input and actual temporary
folder's volume/FileID must agree. Reusing an earlier owner, changing the
row/folder, or relabeling a scope cannot substitute the identity.
The underlying `presentWindowsPairWriterReceipt` adapter still accepts
a typed writer result paired to its original command and separate
terminal evidence, not a bare failure. Admitted rename without readback
is unknown; a later contradictory negative cannot unlock a retry.

**The capture route is not mounted.** The device page's existing permission
diagnostic does not provide a trusted authorization to the recording
worker. The separate Windows exact-input executable is a different process
and cannot substitute for the Workbench's app-scoped permission, even when
its diagnostic succeeds. The next integration requires the same chosen
native application/logon/window, a retained awaited capability with fresh
revocation and scope proof, the exact authorized endpoint and reviewed
channel, independently confirmed creation in the actually selected folder,
and a separate direct **Start** action. The existing paired presenter and
writer enforce these boundaries, but Win10/11 physical permission/driver
Start/Stop and end-to-end admission are not proven by this pane.

## Private fixture

With the same developer profile plus
`-DVOXGLEAM_BUILD_WINDOWS_CONSENT_HOST_FIXTURE=ON`, run the existing
`VGConsentHostFixture` in a disposable runner environment. It uses fake
input/permission ports, one disposable NTFS review folder, and synthetic
writer receipt values passed through the real read-only UI. It checks
explicit entry/exit and keyboard/accessibility isolation, blocked Start and
covered directory actions, verified-vs-unknown typed receipt copy, crossed
A/B rejection on both row and actual disposable folder identity, and
retirement of the old receipt when the input changes. Do not launch VoxGleamDesktop or use any actual
microphone/permission request to run this fixture.
