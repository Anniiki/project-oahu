# Native path compatibility in isolated diagnostics

This change concerns the project's Win32 observation DLL. It does not reconstruct
a game routine, change activation, or establish the cause of the offline
new-game hang.

## Name handling

Write requests are classified before DOS path normalization. A native
`\??\X:\...` file path can pass the existing confinement checks, and so can
the `\DosDevices` prefix, an older name of the same place. Refusing that second
form is the likely cause of "Could not write license data!", reported by a
player on 26 December 2026: the game could not save its own license data. This
was not reproduced here. The spaces and dots that end a name, which Win32
drops, are given back for the real open: the game asks for such a name. Other DOS
device forms are refused rather than interpreted as files in the current
directory. Existing explicit input-device and system-service forwarding remains
in effect.

A bare NT name without a root handle returns `STATUS_OBJECT_PATH_SYNTAX_BAD`.
An absolute name supplied with a root handle returns `STATUS_INVALID_PARAMETER`.
Other unconfined name forms return `STATUS_ACCESS_DENIED`. These are diagnostic
confinement decisions, not fabricated successful device responses.

Trailing separators are removed for canonical parent and protected-root checks,
then restored for the real kernel open. Windows decides whether the requested
target is a directory. Missing-parent errors, reparse refusals and original
installation/save protections remain enforced.

## Folders that are links, and writes Windows redirects

The game has no manifest. Windows therefore redirects what it writes in a
protected folder (Program Files, ProgramData) to the player's VirtualStore, by a
reparse. The hook opened every checked path with `OBJ_DONT_REPARSE`: the same
request succeeded without the hook and failed with it, status `0xC000050B`
(measured 2026-12-30 on Windows 11, x86 process without a manifest, no game
involved). When Windows answers with that status, the checked path is now opened
again without the flag.

The log of a tester who had the license message with 0.1.6 shows the same status
on all of their 982 writes, in the game copy, the temporary folder and our own
profile. Why every name meets a reparse there is not known. The variant
`reparse-everywhere` reproduces that answer, and the whole witness passes with it.

Before the second open, the rules are applied to the device path of the folder:
a drive letter that stands for a folder of the source (SUBST) shows no link
attribute, and its write stays refused (`source-behind-a-drive`). So does a write
through a network share, which can lead back to this computer (`network-share`).
When the real place cannot be read, the names decide between two volumes; any
other letter is refused (`real-place-unknown`). The open of an input device has
the same second attempt.

A folder on the path that is a link (`All Users`, `Documents and Settings`, a
folder the player moved) was refused. It is now followed, and the
rules for the source saves and the original installation apply to the place it
leads to. An open of the link itself stays refused.

`game-data-write-failed` gives, for each write that did not go through, who
refused it, the kind of place, the status and the state of the file, without a
path. `process-write-rights` says whether the process is elevated and whether
Windows redirects its writes. The witness is linked without the manifest section
that turns the redirection off, so it runs as the game does.

`file-link-cause` is written once, at the first such answer. It opens the folder
with the flag by its letter, by the name of its volume, then the drive alone, and
gives the three statuses and the kind of letter. A failure by letter only points
at the letter; a failure by volume points at something below, such as a filter.

The message itself has not been reproduced here: the tester's next start decides.

## Documents decisions

The three Documents hooks log bounded reasons for accepted or refused requests,
including null/current-user tokens, invalid tokens and null output pointers.
These events contain no SID, token handle or Documents path.

Each event name retains its first 512 individual lines, then uses periodic
counter summaries. Emitted counters are exact snapshots; detailed reasons above
the limit and a complete final history are not guaranteed. This limit preserves
bounded logging during the 100,001-call flood fixture.

## Native validation

The unchanged hooks failed the new decision checks. With the adverse witness,
invented device, bare-name and absolute-with-root requests incorrectly created
files in the isolated directory, while trailing-separator directory requests
failed with a missing-parent error. Detached witness stderr was unavailable;
these red results were verified through those files and the observation log.

The proposed hooks compile under MSVC Win32, C++ latest, `/W4 /WX`. Four native
tests pass: Documents/path behavior, source-write mutation detection, launcher
lifecycle and late-load refusal. Only source-owned fixtures ran. No successful
new-game session or multiplayer restoration is claimed.
