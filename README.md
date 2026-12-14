# DocxReader – Nextpad++ plugin (macOS)

Open Word documents directly in Nextpad++.

Open a `.docx` with **File → Open**, drop it on the window, or choose
**Plugins → DocxReader → Open DOCX…**. DocxReader turns it into a read-only
tab of clean, searchable text. Copy a paragraph, export a table to Markdown,
or save the text as UTF-8. Microsoft Word is not needed. The plugin works
offline and collects no data.

**Requires Nextpad++ 1.1.5 or later.** Earlier versions don't tell plugins
which tabs are opened and closed; there the plugin stays inactive and says so.

This is the macOS port of [DocxReader](https://github.com/imaxxero/DocxReader)
for Notepad++ by imaxxero (version 1.1.2). The DOCX reader in `src/engine` is
the upstream code. Its Windows file access and XML reader (XmlLite) are
replaced by POSIX calls and libxml2. The plugin shell is rewritten for the
Nextpad++ macOS plugin interface.

## Menu commands

| Command | What it does |
|---|---|
| Open DOCX… | Opens a `.docx` as a preview tab. Its size is checked (64 MiB) before it is read. |
| Reload Document | Reads the original again, with the current settings. |
| Export as TXT… | Saves the text as a UTF-8 file. |
| Export as Markdown… | Saves Markdown: headings, lists, links, tables and notes, where the document has them. |
| Settings… | What the preview includes (see below). |
| About | |

There are no default shortcuts. You can assign them in
**Edit → Shortcut Mapper… → Plugin commands**.

**Settings** has the Windows plugin's nine options:
- Show image placeholders, and their alternative text.
- Convert headings to Markdown.
- Preserve tables.
- Include headers and footers.
- Include footnotes.
- Include document metadata.
- Include comments.
- Include hidden Word text.

Metadata, comments and hidden text are left out by default. Changes apply to
documents opened or reloaded afterwards. The settings are stored in
`~/Library/Application Support/Nextpad++/plugins/Config/DocxReader.ini`, with
the same keys as on Windows.

## What comes through
Paragraphs, headings, list labels and table cells come out in document
order. Images can contribute a placeholder and their alternative text, and
fields show their saved results. Equations become text expressions, and
charts contribute their labels and cached values. Ordinary and Strict
WordprocessingML documents are read.

Page layout, fonts, image rendering and embedded Office objects are not part
of the preview. Merged tables and floating objects can read differently from
the Word page. Legacy `.doc`, `.docm`, password-protected documents, ZIP64
packages and files on network volumes are not supported. The limits are 64
MiB per document, 4,096 ZIP entries, 12 MiB per XML part (24 MiB in all), and
8 MiB of text per output.

## How the preview tab works on macOS

On Windows the preview is an unsaved ("untitled") tab with the document's
name. Nextpad++ can't name an untitled tab yet (`NPPM_SETUNTITLEDNAME`,
tracked as nppmac-xqf.7). Until it can, the plugin writes the preview text
to a private file named after the document and opens that:

```
~/Library/Application Support/Nextpad++/plugins/Config/DocxReader/previews/<id>/<document>.docx
```

* The tab shows the document's name. The window title and Open Recent show
  the preview file's path.
* The folder is readable only by you. The plugin removes a preview's file
  when you close its tab, and removes any left over when Nextpad++ starts.
* Previews come back after a restart. The plugin links each one to its
  document again and reads it again, with the current settings. If the
  document is gone, the stored text stays and can't be exported.
* The preview file holds the document's text for as long as its tab is open.
  On Windows the text stays in memory only. Keep that in mind for sensitive
  documents.

Once Nextpad++ supports `NPPM_SETUNTITLEDNAME`, the plugin uses unsaved tabs,
as on Windows, with no file. It checks this the first time it opens a
document in a session; no update to the plugin is needed.

At quit, Windows puts each preview's document back in its place in the
session, so the next start opens the documents again rather than copies of
their text. On macOS this also needs `NPPN_BEFORESHUTDOWN` to arrive before
the session is saved (nppmac-xqf.8). The plugin checks for that at quit
time, so it starts working once Nextpad++ sends it.

## Differences from the Windows plugin
* **Preview tabs are files** until Nextpad++ can name unsaved tabs (see
  above).
* **Links:** a document reached through a linked folder is read, because
  macOS itself puts `/tmp` and `/var` behind links. A link as the document
  itself is refused, as is a link as the export destination. Windows refuses
  any junction in the path.
* **Exports:** the Save panel asks before it replaces an existing file, and
  a confirmed replace happens in one atomic step. Windows refuses existing
  file names. Without a confirmation, an existing file is never replaced.
* **Open documents can change.** Windows stops other programs from writing
  to a document while its preview is open. macOS has no such lock, so after
  saving a change in Word, use **Reload Document**.
* **iCloud:** a document that is in iCloud but not downloaded is refused
  with a message rather than downloaded. Windows treats offline files the
  same way.
* A document cloned into the other view loses the clone when it becomes a
  preview.

## Install

**From Plugins Admin.** DocxReader is in the Nextpad++ plugin store:
**Plugins → Plugins Admin**.

**By hand.** Unzip the release archive, move the `DocxReader` folder into
`~/Library/Application Support/Nextpad++/plugins/`, and restart Nextpad++.

## Build from source

Needs the Xcode command line tools, CMake 3.20 or later and Python 3 (for the
test fixtures). The build uses no network.

```sh
cmake -S . -B build
cmake --build build
```

That produces `build/DocxReader.dylib`. It's universal (Apple Silicon and
Intel), runs on macOS 11 or later, and records its version in the file.

```sh
ctest --test-dir build    # tests
cmake --install build     # copy the plugin into Nextpad++; quit Nextpad++ first
```

The tests:
- `docx-parser`: upstream's parser suite. It runs on fixtures generated by
  `tests/fixtures.py` (a port of upstream's PowerShell recipes, kept in
  `tests/upstream/`) and on upstream's 128-document regression corpus. A
  second build runs it under UndefinedBehaviorSanitizer.
- `docx-port`: where libxml2 and POSIX replace XmlLite and Win32.
- `docx-shell`: the settings file, tab names and the preview store.

## License

GPL-3.0-or-later, as the original plugin (see `LICENSE`). Third-party
components and their notices: `THIRD_PARTY_NOTICES.md`.
