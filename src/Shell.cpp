#include "Shell.h"
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <fcntl.h>
#include <stdexcept>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>

namespace shell {

// ---------------------------------------------------------------- settings
const std::vector<SettingKey>& settingKeys() {
    static const std::vector<SettingKey> keys = {
        {"ShowImages", &docx::Options::images},
        {"ShowImageAlt", &docx::Options::imageAlt},
        {"MarkdownHeadings", &docx::Options::markdownHeadings},
        {"PreserveTables", &docx::Options::tables},
        {"IncludeHeadersAndFooters", &docx::Options::headers},
        {"IncludeFootnotes", &docx::Options::footnotes},
        {"IncludeMetadata", &docx::Options::metadata},
        {"IncludeComments", &docx::Options::comments},
        {"ShowHiddenText", &docx::Options::hiddenText},
    };
    return keys;
}

static std::string trim(std::string s) {
    const auto b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    const auto e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

static bool iequals(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
    return true;
}

static std::vector<std::string> lines(const std::string& text) {
    std::vector<std::string> out;
    size_t start = 0;
    while (start < text.size()) {
        auto end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        out.push_back(line);
        start = end + 1;
    }
    return out;
}

static bool isSection(const std::string& line, std::string* name = nullptr) {
    const auto t = trim(line);
    if (t.size() < 2 || t.front() != '[' || t.back() != ']') return false;
    if (name) *name = trim(t.substr(1, t.size() - 2));
    return true;
}

docx::Options parseSettings(const std::string& ini, docx::Options options) {
    bool inPreview = false;
    for (const auto& line : lines(ini)) {
        std::string section;
        if (isSection(line, &section)) { inPreview = iequals(section, "Preview"); continue; }
        if (!inPreview) continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const auto key = trim(line.substr(0, eq));
        const auto value = trim(line.substr(eq + 1));
        for (const auto& setting : settingKeys()) {
            if (!iequals(key, setting.key)) continue;
            // GetPrivateProfileInt: a leading integer, anything else keeps the default.
            char* end = nullptr;
            const long number = std::strtol(value.c_str(), &end, 10);
            if (end != value.c_str()) options.*setting.field = number != 0;
        }
    }
    return options;
}

std::string writeSettings(const std::string& ini, const docx::Options& options) {
    std::string section = "[Preview]\n";
    for (const auto& setting : settingKeys())
        section += std::string(setting.key) + (options.*setting.field ? "=1\n" : "=0\n");
    std::string out;
    bool replaced = false, skipping = false;
    for (const auto& line : lines(ini)) {
        std::string name;
        if (isSection(line, &name)) {
            skipping = iequals(name, "Preview");
            if (skipping) {
                if (!replaced) out += section;
                replaced = true;
                continue;
            }
        }
        if (!skipping) out += line + "\n";
    }
    if (!replaced) {
        if (!out.empty() && out.back() != '\n') out += "\n";
        out += section;
    }
    return out;
}

bool readFile(const std::string& path, std::string& out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    out.clear();
    char buffer[65536];
    size_t n;
    while ((n = std::fread(buffer, 1, sizeof buffer, f)) > 0) out.append(buffer, n);
    const bool ok = !std::ferror(f);
    std::fclose(f);
    return ok;
}

bool writeFileAtomically(const std::string& path, const std::string& data, unsigned mode) {
    std::string temp = path + ".XXXXXX";
    const int fd = mkstemp(temp.data());
    if (fd < 0) return false;
    bool ok = fchmod(fd, static_cast<mode_t>(mode)) == 0;
    for (size_t done = 0; ok && done < data.size();) {
        const auto n = write(fd, data.data() + done, data.size() - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) ok = false;
        else done += static_cast<size_t>(n);
    }
    ok = ok && fsync(fd) == 0;
    ok = (close(fd) == 0) && ok;
    if (ok && rename(temp.c_str(), path.c_str()) == 0) return true;
    unlink(temp.c_str());
    return false;
}

// ---------------------------------------------------------------- names
bool isDocxPath(const std::string& path) {
    const auto name = fileName(path);
    return name.size() > 5 && iequals(name.substr(name.size() - 5), ".docx");
}

std::string fileName(const std::string& path) {
    const auto slash = path.rfind('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string stem(const std::string& path) {
    const auto name = fileName(path);
    const auto dot = name.rfind('.');
    return dot == std::string::npos || dot == 0 ? name : name.substr(0, dot);
}

std::string parentDirectory(const std::string& path) {
    const auto slash = path.rfind('/');
    if (slash == std::string::npos) return {};
    return slash == 0 ? "/" : path.substr(0, slash);
}

// UTF-16 code units of a UTF-8 string (codepoints above U+FFFF count as a
// surrogate pair = 2 units); and a truncation that cuts at a character
// boundary so at most maxUnits remain.
static size_t utf16Units(const std::string& s) {
    size_t units = 0;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = s[i];
        const size_t len = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : 4;
        units += len == 4 ? 2 : 1;
        i += len;
    }
    return units;
}

static std::string truncateToUtf16Units(const std::string& s, size_t maxUnits) {
    size_t units = 0, i = 0;
    while (i < s.size()) {
        const unsigned char c = s[i];
        const size_t len = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : 4;
        const size_t u = len == 4 ? 2 : 1;
        if (units + u > maxUnits) break;
        units += u;
        i += len;
    }
    return s.substr(0, std::min(i, s.size()));
}

std::string previewName(const std::string& base, unsigned number) {
    std::string name;
    for (const unsigned char c : base)
        name += (c < 32 || c == 127 || std::string_view("\\/:*?\"<>|").find(static_cast<char>(c)) != std::string_view::npos)
                    ? '_' : static_cast<char>(c);
    name = trim(name);
    if (name.empty() || name == "." || name == "..") name = "Document.docx";
    // The host (1.1.5+) refuses untitled names longer than 63 UTF-16 units,
    // and createUntitled latches Support::No for the whole session on a
    // refusal — so the name plus this attempt's " [n]" suffix must ALWAYS
    // fit. Cut whole characters and keep an ellipsis + extension tail.
    const std::string suffix = number > 1 ? " [" + std::to_string(number) + "]" : std::string();
    const size_t cap = 63 - suffix.size();   // suffix is ASCII: bytes == units
    if (utf16Units(name) > cap)
        name = truncateToUtf16Units(name, cap - 6) + "\xE2\x80\xA6.docx";   // "…" = 1 unit + ".docx" = 5
    return name + suffix;
}

// ---------------------------------------------------------------- previews
static constexpr char kSource[] = ".source";

static bool isPreviewId(const std::string& id) {
    if (id.size() != 8) return false;
    for (const char c : id)
        if (!std::isalnum(static_cast<unsigned char>(c))) return false;
    return true;
}

static void makeDirectories(const std::string& path) {
    std::string partial;
    size_t start = 0;
    while (start <= path.size()) {
        auto end = path.find('/', start);
        if (end == std::string::npos) end = path.size();
        partial = path.substr(0, end);
        if (!partial.empty() && mkdir(partial.c_str(), 0700) != 0 && errno != EEXIST)
            throw std::runtime_error("Could not create the DocxReader preview folder.");
        start = end + 1;
    }
}

static void writeNew(const std::string& path, const std::string& data) {
    const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) throw std::runtime_error("Could not create the preview file.");
    bool ok = true;
    for (size_t done = 0; ok && done < data.size();) {
        const auto n = write(fd, data.data() + done, data.size() - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) ok = false;
        else done += static_cast<size_t>(n);
    }
    ok = (close(fd) == 0) && ok;
    if (!ok) {
        unlink(path.c_str());
        throw std::runtime_error("Could not write the preview file.");
    }
}

std::string PreviewStore::create(const std::string& name, const std::string& source, const std::string& text) const {
    if (name.empty() || name == kSource || name.find('/') != std::string::npos)
        throw std::runtime_error("Invalid preview name.");
    makeDirectories(root_);
    std::string dir = root_ + "/XXXXXXXX";
    if (!mkdtemp(dir.data())) throw std::runtime_error("Could not create a preview folder.");
    const auto file = dir + "/" + name;
    try {
        writeNew(dir + "/" + kSource, source);
        writeNew(file, text);
    } catch (...) {
        unlink((dir + "/" + kSource).c_str());
        rmdir(dir.c_str());
        throw;
    }
    return file;
}

bool PreviewStore::owns(const std::string& path) const {
    const auto dir = parentDirectory(path);
    const auto name = fileName(path);
    return !name.empty() && name != kSource && parentDirectory(dir) == root_ && isPreviewId(fileName(dir));
}

std::optional<std::string> PreviewStore::sourceOf(const std::string& path) const {
    if (!owns(path)) return std::nullopt;
    std::string source;
    if (!readFile(parentDirectory(path) + "/" + kSource, source) || source.empty() || source[0] != '/')
        return std::nullopt;
    return source;
}

void PreviewStore::remove(const std::string& path) const {
    if (!owns(path)) return;
    const auto dir = parentDirectory(path);
    unlink(path.c_str());
    unlink((dir + "/" + kSource).c_str());
    rmdir(dir.c_str());   // fails, and keeps the folder, if anything else is in it
}

std::vector<std::string> PreviewStore::list() const {
    std::vector<std::string> files;
    DIR* root = opendir(root_.c_str());
    if (!root) return files;
    while (const dirent* entry = readdir(root)) {
        const std::string id = entry->d_name;
        if (!isPreviewId(id)) continue;
        const auto dir = root_ + "/" + id;
        DIR* inner = opendir(dir.c_str());
        if (!inner) continue;
        std::vector<std::string> names;
        while (const dirent* item = readdir(inner)) {
            const std::string name = item->d_name;
            if (name != "." && name != ".." && name != kSource) names.push_back(name);
        }
        closedir(inner);
        if (names.size() == 1) files.push_back(dir + "/" + names.front());
    }
    closedir(root);
    return files;
}

size_t PreviewStore::purge(const std::set<std::string>& keep) const {
    size_t removed = 0;
    for (const auto& file : list()) {
        if (keep.count(file)) continue;
        remove(file);
        ++removed;
    }
    return removed;
}

} // namespace shell
