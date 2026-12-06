# Contributing

Issues and pull requests are welcome. Building and the release and development builds are described in
[docs/install.md](docs/install.md#building).

## Code

- Comments and documentation say what the code does, and why when the reason is a fact about Live, the MPC or
  macOS. They do not tell how the code came to be: no dates, no earlier versions or removed features, no review notes,
  no names of people.
- Keep the realtime parts realtime: no allocation, locks, logging or file I/O on an audio path.
- A change to the protocol between the script, the helper and lrmpc changes `common/lr_proto.h` and every side in the
  same commit: they always ship together.
- A release build carries nothing that only development uses (`--dev` adds it); see "Release and development
  builds" in docs/install.md.

## What does not belong in the repository

- Personal data: network addresses, host names, user paths, e-mail addresses, names of real Sets or projects. Screen
  pictures in `docs/images` show made-up content only.
- Recordings, dumps, captures, screenshots of test runs and other test data.
- Binary files other than the pictures in `docs/images` and the fonts in `third_party/fonts`.
- Material from other products that is not ours to distribute (fonts, presets, code from other applications).

## Commits

- One topic per commit. The subject names the area and the change (`Mixer: ...`, `Installer: ...`); the body says
  what changed and why.
- Before a pull request: `cd install/core && go vet ./... && go test ./...`, `sh mpc/build.sh` and
  `sh install/build.sh`.

## Licence

Contributions are accepted under the repository's licence, GPL-2.0-or-later.
