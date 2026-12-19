# Wayland's protocol descriptions in QOS

The XML descriptions of the Wayland protocols the server speaks
(`Docs/Wayland.md`). `tools/wayland_protocol.py` turns them into C++ at build
time (`Src/user/wayland/protocol/`). Each file carries its own licence (MIT)
in its `<copyright>` element.

- `wayland.xml`: the core protocol, from Wayland 1.22.0 (Ubuntu's
  `libwayland-dev` 1.22.0-2.1build1, `/usr/share/wayland/wayland.xml`),
  SHA-256 `053bdb354709893dbfb5cee4ee6fbb3eadb4fed78e6d761bb7dc8f30513d6541`.
- `xdg-shell.xml`: xdg-shell (stable), from wayland-protocols 1.45 (Ubuntu's
  `wayland-protocols` 1.45-1~ubuntu0.24.04.2,
  `/usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml`),
  SHA-256 `9d9e27038ca722f159a361293f8c6cd270dab907ab52de5b8ecfbb8d6b9651c2`.

No local changes.
