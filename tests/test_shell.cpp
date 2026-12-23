// Tests for src/Shell.cpp: the settings file, tab names and the preview store.
#include "Shell.h"
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <sys/stat.h>
#include <unistd.h>

namespace {
int checks = 0, failures = 0;
void check(bool condition, const char* what) {
    ++checks;
    if (!condition) { ++failures; std::cout << "FAIL " << what << '\n'; }
}
mode_t modeOf(const std::string& path) {
    struct stat st {};
    return lstat(path.c_str(), &st) == 0 ? (st.st_mode & 0777) : 0;
}
bool exists(const std::string& path) { struct stat st {}; return lstat(path.c_str(), &st) == 0; }
}

int main() {
    using namespace shell;

    // ---- settings: the Windows plugin's DocxReader.ini
    docx::Options defaults;
    auto o = parseSettings("");
    check(o.images == defaults.images && o.metadata == defaults.metadata && o.hiddenText == defaults.hiddenText,
          "empty file keeps the defaults");
    o = parseSettings("[Other]\r\nShowImages=0\r\n[preview]\r\n IncludeMetadata = 1 \r\nShowImages=0\r\nShowHiddenText=7\r\nIncludeComments=x\r\n");
    check(!o.images && o.metadata && o.hiddenText && o.comments == defaults.comments,
          "keys, case-insensitive section, CRLF, non-numbers ignored");
    docx::Options all;
    for (const auto& k : settingKeys()) all.*k.field = true;
    const auto written = writeSettings("; note\n[Other]\nA=1\n[Preview]\nShowImages=0\nStale=1\n[Tail]\nB=2\n", all);
    check(written == "; note\n[Other]\nA=1\n[Preview]\nShowImages=1\nShowImageAlt=1\nMarkdownHeadings=1\nPreserveTables=1\n"
                     "IncludeHeadersAndFooters=1\nIncludeFootnotes=1\nIncludeMetadata=1\nIncludeComments=1\nShowHiddenText=1\n"
                     "[Tail]\nB=2\n", "section replaced, others kept");
    check(writeSettings("", defaults).rfind("[Preview]\n", 0) == 0, "section added to an empty file");
    for (const auto& k : settingKeys()) {
        docx::Options one;
        one.*k.field = !(one.*k.field);
        check(parseSettings(writeSettings("", one)).*k.field == one.*k.field, "round trip of each key");
    }

    // ---- names
    check(isDocxPath("/a/Report.DOCX") && !isDocxPath("/a/x.docm") && !isDocxPath(".docx") && !isDocxPath("/a/b.docx.txt"),
          "isDocxPath");
    check(fileName("/a/b/c.docx") == "c.docx" && stem("/a/c.d.docx") == "c.d" && parentDirectory("/a/b.docx") == "/a" &&
          parentDirectory("/b.docx") == "/", "path helpers");
    check(previewName("Report.docx", 1) == "Report.docx", "plain name");
    check(previewName("Report.docx", 3) == "Report.docx [3]", "numbered name");
    check(previewName("a:b/c*?.docx", 1) == "a_b_c__.docx", "reserved characters replaced");
    check(previewName("  ", 1) == "Document.docx", "empty name");
    // Length policy: the host (1.1.5+) refuses untitled names over 63 UTF-16
    // units, so previewName must keep name+suffix within that for EVERY
    // attempt number (a refusal latches Support::No for the session).
    std::string longName;
    for (int i = 0; i < 60; ++i) longName += "\xC5\xBE";   // 120 bytes / 60 units of "ž"
    longName += ".docx";                                    // 65 units total
    std::string zh57;
    for (int i = 0; i < 57; ++i) zh57 += "\xC5\xBE";
    check(previewName(longName, 1) == zh57 + "\xE2\x80\xA6.docx", "long name cut to 63 UTF-16 units");
    check(previewName(std::string(58, 'a') + ".docx", 1) == std::string(58, 'a') + ".docx",
          "63-unit name passes unchanged");
    check(previewName(std::string(59, 'a') + ".docx", 1) == std::string(57, 'a') + "\xE2\x80\xA6.docx",
          "64-unit name cut");
    std::string zh52;
    for (int i = 0; i < 52; ++i) zh52 += "\xC5\xBE";
    check(previewName(longName, 12) == zh52 + "\xE2\x80\xA6.docx [12]",
          "retry suffix counted against the cap");
    std::string boundary(95, 'a');
    boundary += "\xC5\xBE";   // 2-byte character past the cut point
    boundary += std::string(30, 'b');
    check(previewName(boundary, 1) == std::string(57, 'a') + "\xE2\x80\xA6.docx", "cut before the multibyte char");
    check(previewName(std::string(56, 'a') + "\xC5\xBE" + std::string(30, 'b'), 1) ==
              std::string(56, 'a') + "\xC5\xBE" + "\xE2\x80\xA6.docx",
          "whole character kept when it fits exactly");
    std::string clefs;                                       // U+1D11E = 2 UTF-16 units each
    for (int i = 0; i < 35; ++i) clefs += "\xF0\x9D\x84\x9E";
    std::string clefs28;
    for (int i = 0; i < 28; ++i) clefs28 += "\xF0\x9D\x84\x9E";
    check(previewName(clefs + ".docx", 1) == clefs28 + "\xE2\x80\xA6.docx",
          "surrogate pairs count as two units");

    // ---- preview store
    char temp[] = "/tmp/docx-shell-XXXXXX";
    check(mkdtemp(temp) != nullptr, "temp folder");
    const std::string root = std::string(temp) + "/Config/DocxReader/previews";
    PreviewStore store(root);
    check(store.list().empty(), "missing root lists nothing");
    const auto a = store.create("Report.docx", "/Users/x/Report.docx", "Hello\n");
    const auto b = store.create("Report.docx", "/Users/y/Report.docx", "Other\n");
    check(a != b && fileName(a) == "Report.docx" && fileName(b) == "Report.docx", "two previews with the same name");
    std::string text;
    check(readFile(a, text) && text == "Hello\n", "preview text");
    check(modeOf(a) == 0600 && modeOf(parentDirectory(a)) == 0700 && modeOf(root) == 0700, "private permissions");
    check(store.owns(a) && !store.owns(root + "/Report.docx") && !store.owns("/Users/x/Report.docx") &&
          !store.owns(parentDirectory(a) + "/.source"), "owns");
    check(store.sourceOf(a) == std::optional<std::string>("/Users/x/Report.docx") && !store.sourceOf("/x/y.docx"),
          "sourceOf");
    check(store.list().size() == 2, "list");
    bool threw = false;
    try { store.create(".source", "/x", ""); } catch (const std::runtime_error&) { threw = true; }
    check(threw, "reserved name refused");

    // A folder with anything unexpected in it is never deleted.
    const auto extra = parentDirectory(b) + "/user-file.txt";
    if (FILE* f = std::fopen(extra.c_str(), "w")) { std::fputs("keep", f); std::fclose(f); }
    check(store.purge({a}) == 0 && exists(b) && exists(extra), "purge leaves a folder with extra files");
    std::remove(extra.c_str());
    check(store.purge({a}) == 1 && !exists(b) && !exists(parentDirectory(b)) && exists(a), "purge keeps open previews");
    store.remove(a);
    check(!exists(a) && !exists(parentDirectory(a)) && exists(root), "remove");
    store.remove("/etc/hosts");
    check(exists("/etc/hosts"), "remove ignores files outside the store");

    // Settings written atomically with the given mode.
    const auto ini = std::string(temp) + "/Config/DocxReader.ini";
    check(writeFileAtomically(ini, "[Preview]\nShowImages=0\n") && readFile(ini, text) && !parseSettings(text).images &&
          modeOf(ini) == 0644, "atomic settings write");
    // Clean up this test's own files.
    std::remove(ini.c_str());
    rmdir(root.c_str());
    rmdir((std::string(temp) + "/Config/DocxReader").c_str());
    rmdir((std::string(temp) + "/Config").c_str());
    rmdir(temp);

    std::cout << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
