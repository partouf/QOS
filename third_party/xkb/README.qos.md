# The Wayland server's keymap

`keymap.xkb` is the XKB keymap the Wayland server (`Docs/Wayland.md`) sends
to every keyboard (`wl_keyboard.keymap`), from `data/share/wayland/keymap.xkb`
(`DATA_SHARE` in `tools/build_lib.sh`): US, the evdev keycodes, which the
server's keys are turned into. It is made on the build machine from
`us.xkb`, the names of its parts:

    xkbcomp -w 0 -I/usr/share/X11/xkb -xkb third_party/xkb/us.xkb third_party/xkb/keymap.xkb

with xkbcomp 1.4.6 and xkeyboard-config 2.41 (Ubuntu's `xkb-data`
2.41-2ubuntu1.1), SHA-256
`628e2826eeaf192e1d0fb32cc1356f8a1166db4f7b5c8b1509f0cefa10ae14da`. The
keyboard descriptions it is made from are xkeyboard-config's, under its
licence (MIT-style, `/usr/share/doc/xkb-data/copyright`). No local changes.
