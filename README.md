# Fcitx5 Smart Phrase Addon

This is an external Fcitx5 module. It does not modify or replace the packaged
`fcitx5-chinese-addons` pinyin engine.

It observes pinyin commits, forwarded cursor movement, Backspace and Delete
events, then replays those edits over a bounded shadow text. Any adjacent pair
of Hanzi that survives a correction becomes a low-confidence hypothesis. Later
whole-phrase use promotes the hypothesis; selecting the two characters
separately rejects it.

Managed entries are stored in the existing `pinyin/customphrase` file between
`fcitx5-smart-phrase` markers. Once a phrase reaches the confirmation threshold,
the addon writes it after the current event and asks pinyin to reload it
immediately, so it can be used on the next input without waiting for idle time.

Manual `customphrase` editing remains supported. Content outside the managed
markers is preserved. Existing manual entries take precedence and are not
duplicated by the addon.

The automatic vocabulary limit defaults to 500 entries and can be changed in
the Fcitx5 addon settings (`MaxEntries`, from 1 to 10000). When the limit is
exceeded, the least recently seen managed entry is removed. Unmanaged manual
entries do not count toward or participate in that eviction.

Automatically learned entries that have not been used for 30 days are removed
once by Fcitx's first idle autosave or shutdown save after startup. Later saves
do not scan for expiry again. Manual entries outside the managed block never
expire.

## Dependencies

Arch Linux build dependencies:

- `boost`
- `fcitx5`
- `gcc`
- `libime`
- `meson`
- `ninja`
- `pkgconf`

Runtime dependencies:

- `fcitx5`
- `fcitx5-chinese-addons`
- `libime`

## Build and install

```bash
meson setup build --prefix=/usr
sudo meson install -C build
```

The default installation paths with `--prefix=/usr` are:

```text
/usr/lib/fcitx5/smartphrase.so
/usr/share/fcitx5/addon/smartphrase.conf
```

Restart the running Fcitx5 process after installation so the new addon is
loaded.

The source project does not modify or replace the Pinyin library supplied by
Fcitx5 Chinese addons.
