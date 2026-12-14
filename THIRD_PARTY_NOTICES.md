# Third-party notices

DocxReader's original source and this macOS port are licensed under
GPL-3.0-or-later. The complete GPLv3 text is in [LICENSE](LICENSE). The
components below keep their own copyright notices and terms.

| Component | Files and use | Terms and source |
| --- | --- | --- |
| DocxReader 1.1.2 | `src/engine/` (the DOCX reader), `tests/upstream/`, the fixture recipes ported in `tests/fixtures.py` | GPL-3.0-or-later. [imaxxero/DocxReader](https://github.com/imaxxero/DocxReader) at `561d3f8` |
| Nextpad++ plugin interface | `vendor/NppPluginInterfaceMac.h` | GPL-3.0. [vendor/LICENSE](vendor/LICENSE) · [Source](https://github.com/nextpad-plus-plus/nextpad-plus-plus-macos) |
| Scintilla | `vendor/Scintilla.h`, `vendor/Sci_Position.h`, used at build time | Scintilla license. [vendor/License-Scintilla.txt](vendor/License-Scintilla.txt) |
| miniz 3.1.2 | `third_party/miniz/`. ZIP and inflate code compiled into the plugin. `miniz_export.h` is a local static-build shim. | MIT, with a public-domain dedication also present in the upstream source. The ZIP reader carries the additional credit reproduced below. [Terms](third_party/miniz/LICENSE) · [Source](https://github.com/richgel999/miniz/tree/3.1.2) |

macOS supplies libxml2 (the XML reader that replaces Windows XmlLite) and
the other system libraries. They are part of the operating system and are
not distributed with the plugin. Nextpad++ and Microsoft Word are
distributed separately.

## miniz ZIP reader

The following notice accompanies `miniz_zip.c`. Keep it with redistributions of the plugin.

> Copyright 2013-2014 RAD Game Tools and Valve Software
> Copyright 2010-2014 Rich Geldreich and Tenacious Software LLC
> Copyright 2016 Martin Raiber
> All Rights Reserved.
>
> Permission is hereby granted, free of charge, to any person obtaining a copy
> of this software and associated documentation files (the "Software"), to deal
> in the Software without restriction, including without limitation the rights
> to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
> copies of the Software, and to permit persons to whom the Software is
> furnished to do so, subject to the following conditions:
>
> The above copyright notice and this permission notice shall be included in
> all copies or substantial portions of the Software.
>
> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
> IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
> FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
> AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
> LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
> OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
> THE SOFTWARE.
