# Updates and releases

How a running pipe takes over a new core is described in [ARCHITECTURE.md](ARCHITECTURE.md#a-live-swap). This page is about
where the files come from.

## The feed

The feed is a folder URL. For the official builds it is the latest GitHub release. For each platform it holds

- `core-<build>-<platform>.so`: the core,
- `core-<platform>.meta`: build number, version, ABI, file name, size and hash, signed with Ed25519.

A program accepts a core only if the signature fits the key compiled into it, the hash fits, the platform and ABI are its own
and the build number is higher than the one running. An attacker who controls the feed can therefore withhold an update,
but not plant one or bring back an old one.

## Making a release

    git tag v2026.12.24 && git push origin v2026.12.24

`.github/workflows/release.yml` builds everything, signs it in a separate job and publishes it. Installed copies take it over
while they run, so tag only what is good.

## Keys

| Name in GitHub | Kind | Content |
|---|---|---|
| `PIPE_UPDATE_PUBKEY` | variable | public half of the release key |
| `PIPE_RELEASE_KEY` | secret | `~/.config/pipe/release.key`, base64 |
| `PIPE_KEYSTORE`, `PIPE_KEYSTORE_PASS` | secrets | the Android signing keystore, base64, and its password |

`tools/publish.sh` shows how to compile `tools/release.c`; its `keygen` command makes the release key. Keep a copy of the key and the keystore offline: without the first, installed copies can
never be updated again; without the second, Android refuses the new APK. A fork needs its own keys and its own feed.
