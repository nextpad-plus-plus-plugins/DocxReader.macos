// The plugin's host-independent logic, tested on its own (tests/test_shell.cpp):
// the settings file, tab names, and the store for file-backed previews.
#pragma once
#include "document.h"
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace shell {

// ---------------------------------------------------------------- settings
// DocxReader.ini, section [Preview], with the same keys as the Windows plugin
// (ShowImages=1, ...). A missing file or key keeps the default.
struct SettingKey {
    const char* key;
    bool docx::Options::*field;
};
const std::vector<SettingKey>& settingKeys();

docx::Options parseSettings(const std::string& ini, docx::Options defaults = {});
// `ini` with its [Preview] section replaced by `options` (added when missing);
// other sections and lines stay as they are.
std::string writeSettings(const std::string& ini, const docx::Options& options);

bool readFile(const std::string& path, std::string& out);
// Writes through a temporary file and rename. `mode` for a new file.
bool writeFileAtomically(const std::string& path, const std::string& data, unsigned mode = 0644);

// ---------------------------------------------------------------- names
bool isDocxPath(const std::string& path);
std::string fileName(const std::string& path);
std::string stem(const std::string& path);
std::string parentDirectory(const std::string& path);

// A tab name for the document: `base` with characters a tab name or file name
// can't hold (\ / : * ? " < > | and controls) replaced by '_', and " [n]"
// for number > 1. Long names keep their first 96 bytes (whole characters)
// plus "….docx", as on Windows.
std::string previewName(const std::string& base, unsigned number);

// ---------------------------------------------------------------- previews
// File-backed previews, while Nextpad++ can't name untitled tabs
// (NPPM_SETUNTITLEDNAME, nppmac-xqf.7): <root>/<id>/<name> holds the text and
// <root>/<id>/.source the original's path. Folders are 0700, files 0600.
class PreviewStore {
public:
    explicit PreviewStore(std::string root) : root_(std::move(root)) {}
    const std::string& root() const { return root_; }

    // Writes a new preview and returns its file path. Throws std::runtime_error.
    std::string create(const std::string& name, const std::string& source, const std::string& text) const;
    // Is `path` a preview file in this store (<root>/<id>/<name>)?
    bool owns(const std::string& path) const;
    // The original's path for a preview file, if it is one.
    std::optional<std::string> sourceOf(const std::string& path) const;
    // Removes a preview: its file, .source and folder. Nothing else.
    void remove(const std::string& path) const;
    // Removes every preview whose file isn't in `keep`. Returns how many.
    size_t purge(const std::set<std::string>& keep) const;
    // Every preview file in the store.
    std::vector<std::string> list() const;

private:
    std::string root_;
};

} // namespace shell
