// DocxReader - Nextpad++ plugin (macOS port of DocxReader for Notepad++ by
// imaxxero, https://github.com/imaxxero/DocxReader).
// Opens Word .docx files as read-only text tabs, and exports them as TXT or
// Markdown.
//
// src/engine is the upstream DOCX reader (ported to POSIX and libxml2);
// Shell.cpp is the host-independent part of this file (settings, names, the
// preview store). This file replaces upstream src/plugin.cpp.
//
// A preview is one of two kinds:
//  - untitled: a new tab named after the document with NPPM_SETUNTITLEDNAME,
//    as on Windows. Used when the host supports that message (nppmac-xqf.7).
//  - file-backed: until then, the text is written to a private file named
//    after the document (plugins/Config/DocxReader/previews/<id>/<name>) and
//    opened. The tab then has the document's name, survives a relaunch (the
//    plugin links it to the .docx again and reloads it), and the file is
//    removed when the tab is closed.
// At quit, untitled previews are swapped back to their .docx so the session
// reopens the documents, as on Windows. That needs NPPN_BEFORESHUTDOWN before
// the session is saved (nppmac-xqf.8) and a synchronous NPPM_DOOPEN; the
// plugin checks both at runtime and does nothing when they're missing.
#import <Cocoa/Cocoa.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <atomic>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include "NppPluginInterfaceMac.h"
#include "Scintilla.h"
#include "document.h"
#include "Shell.h"
#include "SettingsWindow.h"
#include <libxml/parser.h>
#include <stdlib.h>

// upstream src/preview_edit.h (unchanged) uses these Windows names.
using LPARAM = intptr_t;
using LRESULT = intptr_t;
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#include "preview_edit.h"

#ifndef DOCXREADER_PORT_VERSION
#define DOCXREADER_PORT_VERSION "1.0.0"
#endif
#define DOCXREADER_UPSTREAM_VERSION "1.1.2"

namespace {

constexpr char kName[] = "DocxReader";
constexpr size_t kMaxPreviews = 32;               // as upstream
constexpr size_t kMaxCached = 48 * 1024 * 1024;   // as upstream
constexpr int kIdmFileNew = 41001;
constexpr int kIdmFileClose = 41003;
constexpr int kIdmTabMoveBackward = 44099;        // IDM_VIEW_TAB_MOVEBACKWARD
constexpr int kLangText = 0;                      // L_TEXT

NppData g_npp;
bool g_ready = false;
bool g_readyFired = false;
// Opened/closed-tab notifications and tab enumeration (NPPN_FILEOPENED,
// NPPM_GETBUFFERIDFROMPOS, NPPM_ACTIVATEDOC, ...) arrived together in the
// Nextpad++ release after 1.1.4. Without them the plugin stays inactive.
bool g_hostSupported = false;
bool g_closing = false;
docx::Options g_options;
std::string g_iniPath;
std::unique_ptr<shell::PreviewStore> g_store;

// Whether the host names untitled tabs (NPPM_SETUNTITLEDNAME). Unknown until
// the first preview is created.
enum class Support { Unknown, Yes, No };
Support g_untitledNames = Support::Unknown;

struct Preview {
    std::string source;                       // the .docx
    std::string file;                         // file-backed preview; empty when untitled
    std::optional<docx::Document> document;   // the last reading: exports use it
    std::optional<docx::Document> pending;    // a reload waiting for the tab to be active
    std::shared_ptr<void> lock;               // keeps the source open
};
std::map<intptr_t, Preview> g_previews;       // by buffer ID

// A file-backed preview opened with NPPM_DOOPEN, waiting for its NPPN_FILEOPENED.
struct PendingFile {
    std::string source;
    docx::Document document;
    std::shared_ptr<void> lock;
    intptr_t raw = 0;     // the .docx tab it replaces, if any
    intptr_t rawPos = -1;
};
std::map<std::string, PendingFile> g_pendingFiles;   // by preview file path

struct Job {
    std::string source;
    intptr_t raw = 0;          // a .docx tab to replace with the preview
    intptr_t reload = 0;       // a preview to read again
};
std::deque<Job> g_queue;
bool g_running = false;
std::unique_ptr<std::jthread> g_worker;

// ---------------------------------------------------------------- host
intptr_t npp(uint32_t msg, uintptr_t w = 0, intptr_t l = 0) {
    return g_npp._sendMessage(g_npp._nppHandle, msg, w, l);
}

NppHandle editor() {
    int which = -1;
    npp(NPPM_GETCURRENTSCINTILLA, 0, (intptr_t)&which);
    if (which < 0) return 0;
    return which == 0 ? g_npp._scintillaMainHandle : g_npp._scintillaSecondHandle;
}

intptr_t sci(uint32_t msg, uintptr_t w = 0, intptr_t l = 0) {
    NppHandle h = editor();
    return h ? g_npp._sendMessage(h, msg, w, l) : 0;
}

intptr_t activeBuffer() { return npp(NPPM_GETCURRENTBUFFERID); }

std::string bufferPath(intptr_t id) {
    char path[4096] = {0};
    npp(NPPM_GETFULLPATHFROMBUFFERID, (uintptr_t)id, (intptr_t)path);
    return path;
}

// The buffer's (view << 30 | index), or -1 when it isn't open.
intptr_t positionOf(intptr_t id, int view = MAIN_VIEW) { return npp(NPPM_GETPOSFROMBUFFERID, (uintptr_t)id, view); }

bool isOpen(intptr_t id) { return id && positionOf(id) >= 0; }

void activate(intptr_t id) {
    const auto pos = positionOf(id);
    if (pos >= 0 && activeBuffer() != id) npp(NPPM_ACTIVATEDOC, (uintptr_t)(pos >> 30), pos & 0x3fffffff);
}

std::vector<intptr_t> openBuffers() {
    std::vector<intptr_t> ids;
    for (int view : {MAIN_VIEW, SUB_VIEW}) {
        const auto count = npp(NPPM_GETNBOPENFILES, 0, view == MAIN_VIEW ? PRIMARY_VIEW : SECOND_VIEW);
        for (intptr_t i = 0; i < count; ++i)
            if (intptr_t id = npp(NPPM_GETBUFFERIDFROMPOS, (uintptr_t)i, view)) ids.push_back(id);
    }
    return ids;
}

void message(NSString *text, NSAlertStyle style = NSAlertStyleWarning) {
    NSAlert *alert = [NSAlert new];
    alert.alertStyle = style;
    alert.messageText = @(kName);
    alert.informativeText = text;
    [alert runModal];
}

void showError(const std::exception& error) { message(@(error.what()) ?: @"Could not complete the operation."); }

// Moves the active tab `id` left until it sits at `index` in its view.
void moveLeft(intptr_t id, intptr_t index) {
    auto pos = positionOf(id);
    while (pos >= 0 && (pos & 0x3fffffff) > index && activeBuffer() == id) {
        npp(NPPM_MENUCOMMAND, 0, kIdmTabMoveBackward);
        const auto next = positionOf(id);
        if (next != pos - 1) break;
        pos = next;
    }
}

// Closes the tabs showing the .docx's raw bytes (`raw` and any clone of it),
// unless one changed. A read error keeps the tab when it is the only one
// left, so "Exit on close the last tab" can't end the app.
void closeRaw(intptr_t raw, const std::string& source, bool keepLastTab = false) {
    (void)raw;
    for (const auto id : openBuffers()) {
        if (bufferPath(id) != source) continue;
        if (keepLastTab && npp(NPPM_GETNBOPENFILES, 0, ALL_OPEN_FILES) <= 1) return;
        activate(id);
        if (activeBuffer() != id || bufferPath(id) != source || sci(SCI_GETMODIFY)) continue;
        npp(NPPM_MENUCOMMAND, 0, kIdmFileClose);
    }
}

// The same document reached by another path (/tmp and /private/tmp).
std::string canonical(const std::string& path) {
    char resolved[PATH_MAX];
    return realpath(path.c_str(), resolved) ? std::string(resolved) : path;
}

// The preview's text: read-only, no undo history, marked unmodified.
bool protectActive() {
    const auto id = activeBuffer();
    if (!g_previews.count(id)) return false;
    if (!sci(SCI_GETREADONLY)) sci(SCI_SETREADONLY, 1);
    return true;
}

bool writeActive(const std::string& text, PreviewState state) {
    auto send = [](unsigned msg, uintptr_t w = 0, intptr_t l = 0) { return sci(msg, w, l); };
    return replacePreview(send, text, state) == PreviewEdit::applied;
}

size_t cachedBytes() {
    size_t total = 0;
    for (const auto& [id, p] : g_previews)
        if (p.document) total += p.document->preview.size() + p.document->text.size() + p.document->markdown.size();
    return total;
}

const Preview* previewOfSource(const std::string& source, intptr_t* id = nullptr) {
    const auto wanted = canonical(source);
    for (auto& [buffer, p] : g_previews)
        if ((p.source == source || canonical(p.source) == wanted) && isOpen(buffer)) {
            if (id) *id = buffer;
            return &p;
        }
    return nullptr;
}

// ---------------------------------------------------------------- previews
void startNext();

// An untitled preview, when the host can name it.
intptr_t createUntitled(const std::string& base, const std::string& text) {
    const auto before = openBuffers();
    npp(NPPM_MENUCOMMAND, 0, kIdmFileNew);
    const auto id = activeBuffer();
    if (!id || std::find(before.begin(), before.end(), id) != before.end() || !bufferPath(id).empty() ||
        sci(SCI_GETLENGTH) || sci(SCI_GETMODIFY))
        throw std::runtime_error("Nextpad++ did not open a new preview tab.");
    bool named = false;
    for (unsigned n = 1; n <= kMaxPreviews + 1 && !named; ++n)
        named = npp(NPPM_SETUNTITLEDNAME, (uintptr_t)id, (intptr_t)shell::previewName(base, n).c_str()) != 0;
    if (!named) {
        g_untitledNames = Support::No;
        // Close the empty tab again (it is new, empty and unmodified).
        if (activeBuffer() == id && !sci(SCI_GETLENGTH) && !sci(SCI_GETMODIFY)) npp(NPPM_MENUCOMMAND, 0, kIdmFileClose);
        return 0;
    }
    g_untitledNames = Support::Yes;
    npp(NPPM_SETBUFFERLANGTYPE, (uintptr_t)id, kLangText);
    sci(SCI_SETREADONLY, 1);
    if (!writeActive(text, PreviewState::fresh)) throw std::runtime_error("Nextpad++ could not display the preview.");
    return id;
}

void finishFilePreview(intptr_t id, PendingFile pending) {
    Preview p{pending.source, bufferPath(id), std::move(pending.document), std::nullopt, std::move(pending.lock)};
    g_previews[id] = std::move(p);
    activate(id);
    npp(NPPM_SETBUFFERLANGTYPE, (uintptr_t)id, kLangText);
    protectActive();
    if (pending.raw && isOpen(pending.raw)) {
        const auto rawPos = positionOf(pending.raw);
        if (rawPos >= 0 && (rawPos >> 30) == (positionOf(id) >> 30)) moveLeft(id, rawPos & 0x3fffffff);
        closeRaw(pending.raw, pending.source);
        activate(id);
    }
}

void createPreview(const std::string& source, docx::Document document, intptr_t raw) {
    intptr_t existing = 0;
    if (previewOfSource(source, &existing)) {
        activate(existing);
        if (raw) closeRaw(raw, source);
        activate(existing);
        return;
    }
    if (g_previews.size() >= kMaxPreviews)
        throw std::runtime_error("Close a DocxReader preview before opening another document.");
    if (cachedBytes() + document.preview.size() + document.text.size() + document.markdown.size() > kMaxCached)
        throw std::runtime_error("Close some DocxReader previews to make room for this document.");
    auto lock = docx::guardSource(source);
    const auto base = shell::fileName(source);
    if (raw) activate(raw);   // the preview opens in the .docx tab's view
    const auto rawPos = raw ? positionOf(raw) : -1;

    if (g_untitledNames != Support::No) {
        if (const auto id = createUntitled(base, document.preview)) {
            g_previews[id] = Preview{source, {}, std::move(document), std::nullopt, std::move(lock)};
            if (raw && rawPos >= 0) {
                if ((rawPos >> 30) == (positionOf(id) >> 30)) moveLeft(id, rawPos & 0x3fffffff);
                closeRaw(raw, source);
            }
            activate(id);
            return;
        }
    }

    // File-backed preview, named after the document. Another open preview
    // with the same name gets " [2]", " [3]", ... as on Windows.
    std::set<std::string> taken;
    for (const auto& [id, p] : g_previews) if (!p.file.empty()) taken.insert(shell::fileName(p.file));
    std::string name;
    for (unsigned n = 1; name.empty() || taken.count(name); ++n) name = shell::previewName(base, n);
    const auto file = g_store->create(name, source, document.preview);
    g_pendingFiles[file] = PendingFile{source, std::move(document), std::move(lock), raw, rawPos};
    if (!npp(NPPM_DOOPEN, 0, (intptr_t)file.c_str())) {
        g_pendingFiles.erase(file);
        g_store->remove(file);
        throw std::runtime_error("Nextpad++ could not open the preview.");
    }
    // NPPM_DOOPEN opens asynchronously in Nextpad++ (synchronously on Windows):
    // NPPN_FILEOPENED finishes the preview, unless it is open already.
    for (const auto id : openBuffers()) {
        if (bufferPath(id) != file || !g_pendingFiles.count(file)) continue;
        auto pending = std::move(g_pendingFiles[file]);
        g_pendingFiles.erase(file);
        finishFilePreview(id, std::move(pending));
        break;
    }
}

void applyPending(intptr_t id) {
    auto it = g_previews.find(id);
    if (it == g_previews.end() || !it->second.pending || activeBuffer() != id) return;
    const auto firstLine = sci(SCI_GETFIRSTVISIBLELINE);
    auto next = std::move(*it->second.pending);
    it->second.pending.reset();
    if (!writeActive(next.preview, PreviewState::ready)) {
        message(@"Nextpad++ could not display the new preview. Reload it before exporting.");
        return;
    }
    it->second.document = std::move(next);
    sci(SCI_GOTOPOS, 0);
    if (firstLine > 0) sci(SCI_SETFIRSTVISIBLELINE, (uintptr_t)firstLine);
}

void finished(const Job& job, std::shared_ptr<docx::Document> document, std::string error) {
    g_running = false;
    if (g_worker) { g_worker->join(); g_worker.reset(); }
    if (g_closing) return;
    @try {
        if (!error.empty()) {
            if (job.raw) closeRaw(job.raw, job.source, true);
            message(@(error.c_str()) ?: @"Could not read the document.");
        } else if (job.reload) {
            auto it = g_previews.find(job.reload);
            if (it != g_previews.end() && isOpen(job.reload)) {
                it->second.pending = std::move(*document);
                applyPending(job.reload);
            }
        } else if (!job.raw || isOpen(job.raw)) {
            try { createPreview(job.source, std::move(*document), job.raw); }
            catch (const std::exception& e) {
                if (job.raw) closeRaw(job.raw, job.source, true);
                showError(e);
            }
        }
    } @finally {
        startNext();
    }
}

void startNext() {
    if (g_running || g_closing || g_queue.empty()) return;
    Job job = g_queue.front();
    g_queue.pop_front();
    g_running = true;
    const auto options = g_options;
    // One document at a time, on a worker thread, as on Windows.
    g_worker = std::make_unique<std::jthread>([job, options](std::stop_token stop) {
        auto document = std::make_shared<docx::Document>();
        std::string error;
        try { *document = docx::read(job.source, options, stop); }
        catch (const std::exception& e) { error = e.what(); }
        catch (...) { error = "Could not read the document."; }
        dispatch_async(dispatch_get_main_queue(), ^{ finished(job, document, error); });
    });
}

void enqueue(Job job) {
    g_queue.push_back(std::move(job));
    startNext();
}

// A .docx opened as raw ZIP bytes (File > Open, drag and drop, a session).
void convertRaw(intptr_t raw, const std::string& source) {
    if (!isOpen(raw) || bufferPath(raw) != source) return;
    for (const auto& job : g_queue) if (job.raw == raw) return;
    intptr_t existing = 0;
    if (previewOfSource(source, &existing)) {
        closeRaw(raw, source);
        activate(existing);
        return;
    }
    activate(raw);
    if (activeBuffer() == raw) {
        if (sci(SCI_GETMODIFY)) {
            message(@"This DOCX has unsaved changes in its tab. The tab was kept so nothing is lost.");
            return;
        }
        sci(SCI_SETREADONLY, 1);   // ZIP bytes are not for editing
    }
    enqueue({source, raw, 0});
}

// A preview file opened by Nextpad++ itself: a restored session, or Open Recent.
void adopt(intptr_t id, const std::string& file) {
    if (g_previews.count(id)) return;
    const auto source = g_store->sourceOf(file);
    if (!source) return;
    Preview p;
    p.source = *source;
    p.file = file;
    try { p.lock = docx::guardSource(*source); } catch (const std::exception&) {}
    g_previews[id] = std::move(p);
    if (activeBuffer() == id) protectActive();
    // Read the original again: settings may have changed, and exports need the
    // Markdown. A missing original keeps the stored text.
    if (g_previews[id].lock) enqueue({*source, 0, id});
}

void scanOpenFiles() {
    std::set<std::string> open;
    for (const auto id : openBuffers()) {
        const auto path = bufferPath(id);
        if (path.empty()) continue;
        open.insert(path);
        if (g_store->owns(path)) adopt(id, path);
        else if (shell::isDocxPath(path)) convertRaw(id, path);
    }
    // Previews no tab shows any more (closed while Nextpad++ wasn't running
    // the plugin, or left by a crash). Only with a complete list of tabs: a
    // preview that is open must never look like a leftover.
    if (openBuffers().size() != static_cast<size_t>(npp(NPPM_GETNBOPENFILES, 0, ALL_OPEN_FILES))) return;
    for (const auto& [file, pending] : g_pendingFiles) open.insert(file);
    g_store->purge(open);
}

void opened(intptr_t id) {
    const auto path = bufferPath(id);
    if (path.empty()) return;
    if (auto it = g_pendingFiles.find(path); it != g_pendingFiles.end()) {
        auto pending = std::move(it->second);
        g_pendingFiles.erase(it);
        finishFilePreview(id, std::move(pending));
    } else if (g_store->owns(path)) {
        adopt(id, path);
    } else if (shell::isDocxPath(path)) {
        convertRaw(id, path);
    }
}

// Removes a file-backed preview's file once no tab shows it.
void releaseFile(const std::string& file) {
    if (file.empty()) return;
    for (const auto id : openBuffers()) if (bufferPath(id) == file) return;
    g_store->remove(file);
}

void closed(intptr_t id) {
    std::erase_if(g_queue, [&](const Job& job) { return job.raw == id || job.reload == id; });
    auto it = g_previews.find(id);
    if (it == g_previews.end()) return;
    const auto file = it->second.file;
    g_previews.erase(it);
    // After the host has finished closing the tab.
    dispatch_async(dispatch_get_main_queue(), ^{ if (!g_closing) releaseFile(file); });
}

void saved(intptr_t id) {
    auto it = g_previews.find(id);
    if (it == g_previews.end()) return;
    const auto path = bufferPath(id);
    if (it->second.file.empty() ? path.empty() : path == it->second.file) return;
    // Saved under another name: the tab is an ordinary file now.
    const auto file = it->second.file;
    g_previews.erase(it);
    dispatch_async(dispatch_get_main_queue(), ^{ releaseFile(file); });
}

// Windows parity (upstream restoreSessionPaths): before the session is saved,
// put each untitled preview's .docx back in its place, so the next launch
// opens the document again rather than an unlinked copy of its text.
void restoreSessionPaths() {
    std::vector<std::pair<intptr_t, std::string>> untitled;
    for (const auto& [id, p] : g_previews)
        if (p.file.empty() && isOpen(id)) untitled.push_back({id, p.source});
    for (const auto& [id, source] : untitled) {
        activate(id);
        if (activeBuffer() != id || sci(SCI_GETMODIFY)) continue;
        const auto pos = positionOf(id);
        try {
            auto check = docx::guardSource(source);
            docx::checkArchiveSize(check);
        } catch (const std::exception&) { continue; }
        if (!npp(NPPM_DOOPEN, 0, (intptr_t)source.c_str())) continue;
        intptr_t raw = 0;
        for (const auto other : openBuffers()) if (bufferPath(other) == source) raw = other;
        // An asynchronous NPPM_DOOPEN can't take part in this session save.
        if (!raw) return;
        if (activeBuffer() == raw && (positionOf(raw) >> 30) == (pos >> 30)) moveLeft(raw, pos & 0x3fffffff);
        activate(id);
        if (activeBuffer() == id && !sci(SCI_GETMODIFY)) npp(NPPM_MENUCOMMAND, 0, kIdmFileClose);
    }
}

// ---------------------------------------------------------------- commands
bool requireHost() {
    if (g_ready) return true;
    if (g_readyFired && !g_hostSupported)
        message(@"DocxReader needs Nextpad++ 1.1.5 or later. This version doesn't tell plugins which tabs "
                @"are open, so it can't show Word documents as text.");
    return false;
}

std::optional<std::string> activePreviewSource(intptr_t* id = nullptr) {
    const auto buffer = activeBuffer();
    auto it = g_previews.find(buffer);
    if (it == g_previews.end()) return std::nullopt;
    if (id) *id = buffer;
    return it->second.source;
}

void openDocx(const std::string& path) {
    intptr_t existing = 0;
    if (previewOfSource(path, &existing)) { activate(existing); return; }
    if (!shell::isDocxPath(path)) throw std::runtime_error("Choose a file with the .docx extension.");
    // Check the size before reading (upstream: plugin-initiated opens).
    auto lock = docx::guardSource(path);
    docx::checkArchiveSize(lock);
    enqueue({path, 0, 0});
}

void cmdOpen() {
    if (g_closing || !requireHost()) return;
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    UTType *docx = [UTType typeWithFilenameExtension:@"docx"];
    if (docx) panel.allowedContentTypes = @[docx];
    panel.message = @"Choose a Word document to open as text.";
    if ([panel runModal] != NSModalResponseOK || !panel.URL) return;
    try { openDocx(panel.URL.path.UTF8String); }
    catch (const std::exception& e) { showError(e); }
}

void cmdReload() {
    if (!requireHost()) return;
    intptr_t id = 0;
    const auto source = activePreviewSource(&id);
    if (!source) { message(@"Select a DocxReader preview to reload."); return; }
    for (const auto& job : g_queue) if (job.reload == id) return;
    try {
        auto check = docx::guardSource(*source);
        docx::checkArchiveSize(check);
    } catch (const std::exception& e) { showError(e); return; }
    enqueue({*source, 0, id});
}

void cmdExport(bool markdown) {
    if (!requireHost()) return;
    intptr_t id = 0;
    const auto source = activePreviewSource(&id);
    if (!source) { message(@"Select a DocxReader preview to export."); return; }
    const auto& p = g_previews[id];
    if (!p.document) {
        message(@"The original document can't be read, so this preview can't be exported. Open the document again.");
        return;
    }
    NSSavePanel *panel = [NSSavePanel savePanel];
    UTType *type = [UTType typeWithFilenameExtension:markdown ? @"md" : @"txt"];
    if (type) panel.allowedContentTypes = @[type];
    panel.title = markdown ? @"Export as Markdown" : @"Export as TXT";
    panel.nameFieldStringValue = [NSString stringWithFormat:@"%s.%@", shell::stem(*source).c_str(), markdown ? @"md" : @"txt"];
    panel.directoryURL = [NSURL fileURLWithPath:@(shell::parentDirectory(*source).c_str()) isDirectory:YES];
    panel.canCreateDirectories = YES;
    if ([panel runModal] != NSModalResponseOK || !panel.URL) return;
    // The preview may have closed while the panel was open.
    auto it = g_previews.find(id);
    if (it == g_previews.end() || !it->second.document) { message(@"The selected preview was closed."); return; }
    const std::string path = panel.URL.path.UTF8String;
    // The Save panel has already asked before replacing an existing file.
    const bool exists = [NSFileManager.defaultManager fileExistsAtPath:panel.URL.path];
    try {
        docx::exportFile(path, markdown ? it->second.document->markdown : it->second.document->text, markdown, exists);
    } catch (const std::exception& e) { showError(e); }
}

void cmdSettings() {
    auto next = g_options;
    if (!docx_show_settings(next)) return;
    std::string ini;
    shell::readFile(g_iniPath, ini);
    if (g_iniPath.empty() || !shell::writeFileAtomically(g_iniPath, shell::writeSettings(ini, next))) {
        message(@"Could not save the DocxReader settings.");
        return;
    }
    g_options = next;
}

void cmdAbout() {
    NSAlert *alert = [NSAlert new];
    alert.messageText = @(kName);
    alert.informativeText = [NSString stringWithFormat:
        @"Version %s for Nextpad++ (macOS), based on DocxReader %s for Notepad++ by imaxxero.\n\n"
        @"Offline DOCX text previews: open a Word document as read-only text, and export it as TXT or "
        @"Markdown. Settings apply to newly opened or reloaded documents.\n\n"
        @"Distributed under the GNU General Public License, version 3 or later.",
        DOCXREADER_PORT_VERSION, DOCXREADER_UPSTREAM_VERSION];
    NSTextView *links = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 220, 10)];
    links.editable = NO;
    links.drawsBackground = NO;
    links.textContainerInset = NSZeroSize;
    NSMutableAttributedString *text = [NSMutableAttributedString new];
    NSMutableParagraphStyle *centered = [NSMutableParagraphStyle new];
    centered.alignment = NSTextAlignmentCenter;
    centered.paragraphSpacing = 3;
    NSDictionary *plain = @{ NSFontAttributeName: [NSFont systemFontOfSize:NSFont.smallSystemFontSize],
                             NSParagraphStyleAttributeName: centered };
    auto addLink = [&](NSString *label, NSString *url) {
        if (text.length)
            [text appendAttributedString:[[NSAttributedString alloc] initWithString:@"\n" attributes:plain]];
        NSMutableDictionary *attrs = [plain mutableCopy];
        attrs[NSLinkAttributeName] = [NSURL URLWithString:url];
        attrs[NSToolTipAttributeName] = url;
        [text appendAttributedString:[[NSAttributedString alloc] initWithString:label attributes:attrs]];
    };
    addLink(@"DocxReader for Notepad++", @"https://github.com/imaxxero/DocxReader");
    addLink(@"Source code (macOS port)", @"https://github.com/nextpad-plus-plus-plugins/DocxReader.macos");
    [links.textStorage setAttributedString:text];
    [links.layoutManager ensureLayoutForTextContainer:links.textContainer];
    NSRect used = [links.layoutManager usedRectForTextContainer:links.textContainer];
    [links setFrameSize:NSMakeSize(220, ceil(used.size.height) + 2)];
    alert.accessoryView = links;
    [alert runModal];
}

void cmdlineArguments(const char* raw) {
    if (!raw) return;
    std::string_view args(raw);
    constexpr std::string_view key = "DocxReader_Open=";
    while (!args.empty()) {
        const auto separator = args.find(';');
        const auto argument = args.substr(0, separator);
        if (argument.starts_with(key) && argument.size() > key.size()) {
            try { openDocx(std::string(argument.substr(key.size()))); }
            catch (const std::exception& e) { showError(e); }
        }
        if (separator == std::string_view::npos) break;
        args.remove_prefix(separator + 1);
    }
}

void loadSettings() {
    char dir[4096] = {0};
    npp(NPPM_GETPLUGINSCONFIGDIR, sizeof(dir), (intptr_t)dir);
    if (!dir[0]) return;
    g_iniPath = std::string(dir) + "/DocxReader.ini";
    std::string ini;
    if (shell::readFile(g_iniPath, ini)) g_options = shell::parseSettings(ini);
    g_store = std::make_unique<shell::PreviewStore>(std::string(dir) + "/DocxReader/previews");
}

// No default shortcuts, as on Windows ("Assign an open shortcut in Shortcut Mapper").
FuncItem g_funcs[] = {
    {"Open DOCX…", cmdOpen, 0, false, nullptr},
    {"Reload Document", cmdReload, 0, false, nullptr},
    {"Export as TXT…", [] { cmdExport(false); }, 0, false, nullptr},
    {"Export as Markdown…", [] { cmdExport(true); }, 0, false, nullptr},
    {"Settings…", cmdSettings, 0, false, nullptr},
    {"About", cmdAbout, 0, false, nullptr},
};

template <class F> void guarded(F f) {
    try { f(); }
    catch (const std::exception& e) { if (!g_closing) showError(e); }
}

} // namespace

// ---------------------------------------------------------------- exports
extern "C" {

NPP_EXPORT void setInfo(struct NppData data) {
    g_npp = data;
    xmlInitParser();   // on the main thread, before the worker uses libxml2
}

NPP_EXPORT const char *getName(void) { return kName; }

NPP_EXPORT struct FuncItem *getFuncsArray(int *nbF) {
    *nbF = (int)(sizeof(g_funcs) / sizeof(g_funcs[0]));
    return g_funcs;
}

NPP_EXPORT void beNotified(struct SCNotification *n) {
    if (!n) return;
    const auto code = n->nmhdr.code;
    const auto id = (intptr_t)n->nmhdr.idFrom;
    switch (code) {
        case NPPN_READY:
            loadSettings();
            g_readyFired = true;
            // There is always at least one tab at this point.
            g_hostSupported = npp(NPPM_GETNBOPENFILES, 0, PRIMARY_VIEW) > 0 &&
                              npp(NPPM_GETBUFFERIDFROMPOS, 0, MAIN_VIEW) != 0;
            g_ready = g_store != nullptr && g_hostSupported;
            g_closing = false;
            // Tabs restored from the session opened before the plugin loaded.
            if (g_ready) guarded([] { scanOpenFiles(); protectActive(); });
            break;
        case NPPN_CANCELSHUTDOWN:
            // The quit was cancelled: convert the documents restoreSessionPaths reopened.
            g_closing = false;
            if (g_ready) guarded([] { scanOpenFiles(); });
            break;
        case NPPN_FILEOPENED:
            // Sent while the host is still inserting the tab: act afterwards.
            if (g_ready && !g_closing)
                dispatch_async(dispatch_get_main_queue(), ^{ if (!g_closing) guarded([id] { opened(id); }); });
            break;
        case NPPN_FILECLOSED:
            if (g_ready) closed(id);
            break;
        case NPPN_FILESAVED:
            if (g_ready) saved(id);
            break;
        case NPPN_BUFFERACTIVATED:
            if (g_ready && !g_closing) { applyPending(activeBuffer()); protectActive(); }
            break;
        case NPPN_READONLYCHANGED:
            // A preview stays read-only (Windows: protect()).
            if (g_ready && !g_closing) protectActive();
            break;
        case NPPN_CMDLINEPLUGINMSG:
            if (g_ready) cmdlineArguments(reinterpret_cast<const char *>(n->nmhdr.idFrom));
            break;
        case NPPN_BEFORESHUTDOWN:
            if (!g_closing && g_ready) {
                g_closing = true;
                guarded([] { restoreSessionPaths(); });
            }
            g_closing = true;
            break;
        case NPPN_SHUTDOWN:
            g_closing = true;
            g_queue.clear();
            if (g_worker) { g_worker->request_stop(); g_worker->join(); g_worker.reset(); }
            break;
    }
}

NPP_EXPORT intptr_t messageProc(uint32_t, uintptr_t, intptr_t) { return 0; }

}
