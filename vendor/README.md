# vendor/

Third-party files, kept byte for byte. Don't edit them. All were copied from
[Nextpad++](https://github.com/nextpad-plus-plus/nextpad-plus-plus-macos) at
commit `351e429` (after v1.1.4).

| File | Source in Nextpad++ | SHA-256 |
|---|---|---|
| `NppPluginInterfaceMac.h` | `src/NppPluginInterfaceMac.h` | `08e2d9a6bef7133ec72c60c61494cc8d621d02e2bb787a6308e7f12d747af939` |
| `Scintilla.h` | `scintilla/include/Scintilla.h` | `a653d92767e54450f78cab6bef5d1be8bc60c90c2c978fcdf284e3092257b1d8` |
| `Sci_Position.h` | `scintilla/include/Sci_Position.h` | `8b72e5c0b677abafc97d90588b05ae9adfc568e6ee119f2e10967703ee230653` |
| `LICENSE` | `LICENSE` | `0b8768e437ce04b7c1f4a2dbd9c860b2bc6fddd7fbc13f6a48797ba7570d48f8` |
| `License-Scintilla.txt` | `scintilla/License.txt` | `185c5a37521316e940ead89cbf0b1ba5862d810c7c966e6c6a14a4a515b23625` |

- `NppPluginInterfaceMac.h` is the plugin interface header of Nextpad++,
  Copyright (C) 2026 Andrey Letov, GPL-3.0. The GPL requires its text to
  accompany the header, so `LICENSE` is included.
- `Scintilla.h` and `Sci_Position.h` provide the message numbers and the
  `SCNotification` layout. They are under the Scintilla license
  (`License-Scintilla.txt`).

The headers are copied so the plugin builds on its own, without the editor's
source tree next to it. When a host header changes, replace the file and
update the commit and checksum above.
