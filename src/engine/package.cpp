#include "package.h"

// macOS port: POSIX file access and libxml2's pull reader replace the Win32
// handles and XmlLite. Everything else is upstream unchanged.
#include <libxml/parser.h>
#include <libxml/xmlreader.h>
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <mutex>
#include <stdio.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <climits>
#include <memory>
#include <utility>

namespace docx {
namespace {

constexpr size_t maxArchive = 64 * MiB;
constexpr size_t maxPart = 12 * MiB;
constexpr size_t maxXml = 24 * MiB;
constexpr size_t maxNodes = 260000;

std::string decode(std::string_view segment);

// An open file descriptor, closed when the last owner goes away.
class FileHandle {
public:
    FileHandle() = default;
    explicit FileHandle(int fd) : fd_(fd) {}
    FileHandle(FileHandle&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
    FileHandle& operator=(FileHandle&& other) noexcept {
        if (this != &other) { reset(); fd_ = std::exchange(other.fd_, -1); }
        return *this;
    }
    FileHandle(const FileHandle&) = delete;
    FileHandle& operator=(const FileHandle&) = delete;
    ~FileHandle() { reset(); }
    int get() const { return fd_; }
    explicit operator bool() const { return fd_ >= 0; }
    void reset() { if (fd_ >= 0) close(fd_); fd_ = -1; }
    int release() { return std::exchange(fd_, -1); }
private:
    int fd_ = -1;
};

std::string lowerAscii(std::string_view value) {
    std::string result(value);
    for (char& c : result) {
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    }
    return result;
}

bool safeSegment(std::string_view component) {
    return !component.empty() && component != "." && component != ".." &&
           std::none_of(component.begin(), component.end(), [](unsigned char c) {
               return c < 32 || c == 127 || c == '\\' || c == ':' || c == '/' || c == '?' || c == '#';
           });
}

bool safeEntry(std::string_view name) {
    if (name.empty() || name.size() > 1024) return false;
    widen(name);
    while (!name.empty()) {
        const auto slash = name.find('/');
        const auto segment = name.substr(0, slash);
        if (!safeSegment(segment) || !safeSegment(decode(segment))) return false;
        if (slash == std::string_view::npos) break;
        name.remove_prefix(slash + 1);
    }
    return true;
}

unsigned little(const std::vector<unsigned char>& bytes, size_t at, unsigned count) {
    unsigned result = 0;
    for (unsigned i = 0; i < count; ++i) result |= unsigned(bytes[at + i]) << (8 * i);
    return result;
}

// The folder is resolved once (macOS system folders such as /tmp and /var are
// symbolic links), then walked again from "/" without following links, so a
// folder swapped for a link while the file is opened is refused. Like the
// Windows build, the volume must be local.
FileHandle parentDirectory(const std::filesystem::path& path) {
    char resolved[PATH_MAX];
    if (!realpath(path.parent_path().c_str(), resolved)) invalid("Cannot access a local parent directory.");
    FileHandle directory(open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (!directory) invalid("Cannot open the source volume.");
    for (const auto& component : std::filesystem::path(resolved).relative_path()) {
        FileHandle next(openat(directory.get(), component.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
        if (!next) invalid("Cannot access a local parent directory.");
        directory = std::move(next);
    }
    struct statfs volume {};
    if (fstatfs(directory.get(), &volume) != 0 || !(volume.f_flags & MNT_LOCAL))
        invalid("Remote volumes are unsupported.");
    return directory;
}

FileHandle openSource(const std::filesystem::path& path) {
    const auto parent = parentDirectory(path);
    const auto name = path.filename();
    struct stat info {};
    // A link as the file itself is refused, as a reparse point is on Windows.
    if (fstatat(parent.get(), name.c_str(), &info, AT_SYMLINK_NOFOLLOW) != 0)
        invalid("Cannot open the DOCX file for reading.");
    if (S_ISLNK(info.st_mode)) invalid("The DOCX must be a regular local file, not a link.");
    // An iCloud file that isn't downloaded would be fetched by opening it.
    if (info.st_flags & SF_DATALESS)
        invalid("The DOCX is in iCloud and isn't downloaded. Download it in Finder first.");
    FileHandle file(openat(parent.get(), name.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
    if (!file) invalid("Cannot open the DOCX file for reading.");
    if (fstat(file.get(), &info) != 0 || !S_ISREG(info.st_mode)) invalid("Invalid local file or directory.");
    return file;
}

size_t archiveSize(int file) {
    struct stat info {};
    if (fstat(file, &info) != 0 || !S_ISREG(info.st_mode))
        invalid("The source must be a regular local file.");
    if (info.st_size < 22 || info.st_size > static_cast<off_t>(maxArchive))
        invalid("The DOCX is empty, truncated, or exceeds the 64 MiB archive limit.");
    return static_cast<size_t>(info.st_size);
}

std::vector<unsigned char> readArchive(const std::filesystem::path& input, std::stop_token stop) {
    if (stop.stop_requested()) invalid("Document loading was cancelled.");
    auto file = openSource(localPath(input));
    std::vector<unsigned char> result(archiveSize(file.get()));
    for (size_t offset = 0; offset < result.size();) {
        if (stop.stop_requested()) invalid("Document loading was cancelled.");
        const size_t chunk = std::min(MiB, result.size() - offset);
        const auto done = pread(file.get(), result.data() + offset, chunk, static_cast<off_t>(offset));
        if (done < 0 && errno == EINTR) continue;
        if (done != static_cast<ssize_t>(chunk)) invalid("Could not read the entire DOCX file.");
        offset += chunk;
    }
    return result;
}

} // namespace

Directory canonicalDirectory(std::vector<unsigned char>& bytes) {
    if (bytes.size() < 22) invalid("The ZIP central directory is missing.");
    const auto floor = bytes.size() - std::min<size_t>(bytes.size(), 65535 + 22);
    for (size_t at = bytes.size() - 22;; --at) {
        if (little(bytes, at, 4) == 0x06054b50 && little(bytes, at + 20, 2) == bytes.size() - at - 22) {
            const auto count = little(bytes, at + 10, 2);
            const auto size = little(bytes, at + 12, 4);
            const auto offset = little(bytes, at + 16, 4);
            if (!count || count > 4096 || size > 4 * MiB || offset > at || size != at - offset ||
                little(bytes, at + 4, 4) || little(bytes, at + 8, 2) != count)
                invalid("Unsupported or invalid ZIP central directory (split or ZIP64 archives are unsupported).");
            if (at >= 20 && little(bytes, at - 20, 4) == 0x07064b50)
                invalid("ZIP64 central directory is unsupported.");
            size_t cursor = offset;
            for (unsigned i = 0; i < count; ++i) {
                if (at - cursor < 46 || little(bytes, cursor, 4) != 0x02014b50 || little(bytes, cursor + 34, 2))
                    invalid("Invalid ZIP central directory member.");
                const size_t record = 46 + little(bytes, cursor + 28, 2) + little(bytes, cursor + 30, 2) +
                                      little(bytes, cursor + 32, 2);
                if (record > at - cursor || little(bytes, cursor + 20, 4) == UINT32_MAX ||
                    little(bytes, cursor + 24, 4) == UINT32_MAX || little(bytes, cursor + 42, 4) == UINT32_MAX)
                    invalid("Unsupported ZIP central directory member.");
                cursor += record;
            }
            if (cursor != at) invalid("Unexpected data in ZIP central directory.");
            // Only expose the validated EOCD to miniz. ZIP comments are never document data.
            bytes.resize(at + 22);
            bytes[at + 20] = bytes[at + 21] = 0;
            return {offset, size, count};
        }
        if (at == floor) invalid("The ZIP central directory is missing.");
    }
}

namespace {
constexpr bool validMemberSizes(unsigned method, uint64_t compressed, uint64_t expanded) {
    return method != 0 || compressed == expanded;
}
static_assert(validMemberSizes(0, 9, 9) && !validMemberSizes(0, 9, 8) && !validMemberSizes(0, 8, 9));
static_assert(validMemberSizes(8, 9, 8));

size_t localEntryEnd(const std::vector<unsigned char>& bytes, size_t central,
                     const mz_zip_archive_file_stat& stat, std::string_view name) {
    constexpr size_t header = 30;
    if (central < header || stat.m_local_header_ofs > central - header)
        invalid("A ZIP member starts outside the archive data.");
    const auto at = static_cast<size_t>(stat.m_local_header_ofs);
    const auto nameSize = little(bytes, at + 26, 2);
    const auto extraSize = little(bytes, at + 28, 2);
    const auto flags = little(bytes, at + 6, 2);
    if (little(bytes, at, 4) != 0x04034b50 || nameSize != name.size() ||
        flags != stat.m_bit_flag || little(bytes, at + 8, 2) != stat.m_method ||
        nameSize + extraSize > central - at - header ||
        std::string_view(reinterpret_cast<const char*>(bytes.data() + at + header), nameSize) != name)
        invalid("The ZIP contains malformed local headers.");
    const auto data = at + header + nameSize + extraSize;
    if (stat.m_comp_size > central - data) invalid("A ZIP member crosses the central directory.");
    const auto end = data + static_cast<size_t>(stat.m_comp_size);
    if (flags & 8) {
        const auto valid = [&](size_t descriptor) {
            return central - descriptor >= 12 && little(bytes, descriptor, 4) == stat.m_crc32 &&
                   little(bytes, descriptor + 4, 4) == stat.m_comp_size &&
                   little(bytes, descriptor + 8, 4) == stat.m_uncomp_size;
        };
        if (central - end >= 16 && little(bytes, end, 4) == 0x08074b50 && valid(end + 4)) return end + 16;
        if (valid(end)) return end + 12;
        invalid("The ZIP contains a malformed data descriptor.");
    }
    if (little(bytes, at + 14, 4) != stat.m_crc32 || little(bytes, at + 18, 4) != stat.m_comp_size ||
        little(bytes, at + 22, 4) != stat.m_uncomp_size) invalid("The ZIP contains inconsistent member sizes or CRC.");
    return end;
}

Ns nsOf(std::string_view uri) {
    using enum Ns;
    if (uri.empty()) return Unqualified;
    if (uri == "http://schemas.openxmlformats.org/wordprocessingml/2006/main" ||
        uri == "http://purl.oclc.org/ooxml/wordprocessingml/main") return Word;
    if (uri == "http://schemas.openxmlformats.org/officeDocument/2006/relationships" ||
        uri == "http://purl.oclc.org/ooxml/officeDocument/relationships") return Rel;
    if (uri == "http://schemas.openxmlformats.org/package/2006/relationships") return Package;
    if (uri == "http://schemas.openxmlformats.org/package/2006/content-types") return Types;
    if (uri == "http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing" ||
        uri == "http://purl.oclc.org/ooxml/drawingml/wordprocessingDrawing") return Drawing;
    if (uri == "http://schemas.openxmlformats.org/drawingml/2006/main" ||
        uri == "http://purl.oclc.org/ooxml/drawingml/main") return DrawingMain;
    if (uri == "http://schemas.openxmlformats.org/drawingml/2006/picture" ||
        uri == "http://purl.oclc.org/ooxml/drawingml/picture") return Picture;
    if (uri == "http://www.w3.org/2000/xmlns/") return NamespaceDeclaration;
    if (uri == "http://schemas.openxmlformats.org/officeDocument/2006/math" ||
        uri == "http://purl.oclc.org/ooxml/officeDocument/math") return Math;
    if (uri == "http://schemas.openxmlformats.org/drawingml/2006/chart" ||
        uri == "http://purl.oclc.org/ooxml/drawingml/chart") return Chart;
    if (uri == "http://schemas.microsoft.com/office/word/2010/wordprocessingShape") return WordShape;
    if (uri == "http://schemas.microsoft.com/office/word/2010/wordprocessingGroup") return WordGroup;
    if (uri == "urn:schemas-microsoft-com:vml") return Vml;
    if (uri == "http://schemas.openxmlformats.org/markup-compatibility/2006") return Markup;
    if (uri == "http://schemas.openxmlformats.org/package/2006/metadata/core-properties") return Core;
    if (uri == "http://purl.org/dc/elements/1.1/") return Dublin;
    if (uri == "http://purl.org/dc/terms/") return DublinTerms;
    return Other;
}

[[noreturn]] void xmlFail() {
    invalid("Invalid or unsupported XML in the DOCX. DTDs and entity declarations are prohibited.");
}

void quiet(void*, const char*, xmlParserSeverities, xmlTextReaderLocatorPtr) {}

// libxml2's pull reader in the role of XmlLite: no DTD (a DOCTYPE fails the
// read, as DtdProcessing_Prohibit does), no entity substitution, no network,
// at most 64 levels of elements, and no messages printed to stderr.
class XmlReader {
public:
    explicit XmlReader(const std::vector<unsigned char>& bytes) {
        static std::once_flag init;
        std::call_once(init, [] { xmlInitParser(); });
        if (bytes.size() > INT_MAX) xmlFail();
        reader_ = xmlReaderForMemory(reinterpret_cast<const char*>(bytes.data()), static_cast<int>(bytes.size()),
                                     nullptr, nullptr, XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING);
        if (!reader_) invalid("Could not allocate an XML reader.");
        xmlTextReaderSetErrorHandler(reader_, quiet, nullptr);
    }
    ~XmlReader() { xmlFreeTextReader(reader_); }
    XmlReader(const XmlReader&) = delete;
    XmlReader& operator=(const XmlReader&) = delete;

    enum Type { End, Element, EndElement, Text, Whitespace, Other };

    Type read() {
        const int status = xmlTextReaderRead(reader_);
        if (status == 0) return End;
        if (status < 0) xmlFail();
        switch (xmlTextReaderNodeType(reader_)) {
            case XML_READER_TYPE_ELEMENT:
                if (xmlTextReaderDepth(reader_) >= 64) xmlFail();
                return Element;
            case XML_READER_TYPE_END_ELEMENT: return EndElement;
            case XML_READER_TYPE_TEXT:
            case XML_READER_TYPE_CDATA: {
                // XmlLite reports whitespace-only text as Whitespace.
                const auto text = value();
                return text.find_first_not_of(" \t\r\n") == std::string_view::npos ? Whitespace : Text;
            }
            case XML_READER_TYPE_WHITESPACE:
            case XML_READER_TYPE_SIGNIFICANT_WHITESPACE: return Whitespace;
            case XML_READER_TYPE_DOCUMENT_TYPE:
            case XML_READER_TYPE_ENTITY_REFERENCE:
            case XML_READER_TYPE_ENTITY:
            case XML_READER_TYPE_NOTATION: xmlFail();
            default: return Other;
        }
    }
    std::string_view localName() const {
        const std::string_view name = text(xmlTextReaderConstLocalName(reader_));
        if (name.size() > 1024) invalid("An XML name exceeds the size limit.");
        return name;
    }
    Ns xmlNamespace() const { return nsOf(text(xmlTextReaderConstNamespaceUri(reader_))); }
    std::string_view value() const {
        const std::string_view result = text(xmlTextReaderConstValue(reader_));
        if (result.size() > maxOutput) invalid("An XML value exceeds the size limit.");
        return result;
    }
    bool isEmptyElement() const { return xmlTextReaderIsEmptyElement(reader_) == 1; }
    unsigned attributeCount() const {
        const int count = xmlTextReaderAttributeCount(reader_);
        if (count < 0) xmlFail();
        return static_cast<unsigned>(count);
    }
    void moveToFirstAttribute() { if (xmlTextReaderMoveToFirstAttribute(reader_) != 1) xmlFail(); }
    void moveToNextAttribute() { if (xmlTextReaderMoveToNextAttribute(reader_) != 1) xmlFail(); }
    void moveToElement() { if (xmlTextReaderMoveToElement(reader_) < 0) xmlFail(); }

private:
    static std::string_view text(const xmlChar* value) {
        return value ? std::string_view(reinterpret_cast<const char*>(value)) : std::string_view();
    }
    xmlTextReaderPtr reader_ = nullptr;
};

Node parseXml(const std::vector<unsigned char>& bytes, size_t& nodes, const Package& package) {
    XmlReader reader(bytes);

    Node root;
    std::vector<Node*> stack{&root};
    XmlReader::Type type;
    while ((type = reader.read()) != XmlReader::End) {
        package.spend();
        if (type == XmlReader::Element) {
            if (++nodes > maxNodes) invalid("The DOCX has too many XML nodes.");
            Node& node = stack.back()->children.emplace_back();
            node.package = &package;
            node.ns = reader.xmlNamespace();
            node.name = std::string(reader.localName());
            const bool empty = reader.isEmptyElement();
            const unsigned attributes = reader.attributeCount();
            if (attributes > 64 || nodes + attributes > maxNodes) invalid("The DOCX has too many XML attributes.");
            nodes += attributes;
            if (attributes) {
                reader.moveToFirstAttribute();
                for (unsigned i = 0; i < attributes; ++i) {
                    node.attributes.push_back({reader.xmlNamespace(), std::string(reader.localName()),
                                               std::string(reader.value())});
                    if (i + 1 < attributes) reader.moveToNextAttribute();
                }
                reader.moveToElement();
            }
            if (node.is(Ns::Markup, "Choice")) {
                // Resolve each prefix at the point of use, including local rebinding.
                auto supported = [&](std::string_view prefix) {
                    auto lookup = [&](const Node& scope) -> std::optional<bool> {
                        for (const auto& a : scope.attributes) {
                            package.spend();
                            if (a.ns != Ns::NamespaceDeclaration || a.name != prefix) continue;
                            if (a.value.size() > 128) return false;
                            const auto ns = nsOf(a.value);
                            return ns == Ns::Word || ns == Ns::Math || ns == Ns::Chart || ns == Ns::Drawing ||
                                   ns == Ns::DrawingMain || ns == Ns::Picture || ns == Ns::Vml ||
                                   ns == Ns::WordShape || ns == Ns::WordGroup;
                        }
                        return {};
                    };
                    if (auto result = lookup(node)) return *result;
                    for (auto s = stack.rbegin(); s != stack.rend(); ++s)
                        if (auto result = lookup(**s)) return *result;
                    return false;
                };
                auto names = node.attr("Requires", Ns::Unqualified);
                while (!names.empty()) {
                    const auto start = names.find_first_not_of(" \t\r\n");
                    if (start == names.npos) break;
                    names.remove_prefix(start);
                    const auto end = names.find_first_of(" \t\r\n");
                    node.supportedChoice = supported(names.substr(0, end));
                    if (!node.supportedChoice || end == names.npos) break;
                    names.remove_prefix(end);
                }
            }
            if (!empty) stack.push_back(&node);
        } else if (type == XmlReader::EndElement) {
            if (stack.size() <= 1) invalid("Invalid XML element nesting.");
            stack.pop_back();
        } else if ((type == XmlReader::Text || type == XmlReader::Whitespace) && stack.size() > 1) {
            auto& node = *stack.back();
            if (type != XmlReader::Whitespace || node.word("t") || node.word("instrText") ||
                node.is(Ns::Math, "t") || node.is(Ns::DrawingMain, "t") ||
                node.ns == Ns::Core || node.ns == Ns::Dublin || node.ns == Ns::DublinTerms) {
                std::string value(reader.value());
                if (value.size() > maxOutput - node.text.size()) invalid("An XML value exceeds the size limit.");
                if (node.text.empty()) node.text = std::move(value);
                else node.text += value;
            }
        }
    }
    if (root.children.size() != 1 || stack.size() != 1) invalid("An XML part has no valid root element.");
    return std::move(root.children.front());
}

std::string_view relationName(std::string_view uri) {
    constexpr std::array prefixes{
        std::string_view("http://schemas.openxmlformats.org/officeDocument/2006/relationships/"),
        std::string_view("http://purl.oclc.org/ooxml/officeDocument/relationships/"),
        std::string_view("http://schemas.openxmlformats.org/package/2006/relationships/metadata/")
    };
    for (auto prefix : prefixes) if (uri.starts_with(prefix)) return uri.substr(prefix.size());
    return {};
}

int hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string decode(std::string_view segment) {
    std::string result;
    for (size_t i = 0; i < segment.size(); ++i) {
        if (segment[i] != '%') { result += segment[i]; continue; }
        if (i + 2 >= segment.size() || hex(segment[i + 1]) < 0 || hex(segment[i + 2]) < 0) return {};
        result += static_cast<char>(16 * hex(segment[i + 1]) + hex(segment[i + 2]));
        i += 2;
    }
    return result;
}

}

// UTF-8 <-> wchar_t (UTF-32 on macOS), rejecting malformed input as the
// Windows conversions with MB_ERR_INVALID_CHARS / WC_ERR_INVALID_CHARS do.
std::wstring widen(std::string_view value) {
    std::wstring result;
    result.reserve(value.size());
    for (size_t i = 0; i < value.size();) {
        const auto lead = static_cast<unsigned char>(value[i]);
        const size_t length = lead < 0x80 ? 1 : (lead >> 5) == 6 ? 2 : (lead >> 4) == 14 ? 3 : (lead >> 3) == 30 ? 4 : 0;
        if (!length || i + length > value.size()) invalid("Invalid UTF-8 text.");
        char32_t code = length == 1 ? lead : length == 2 ? lead & 0x1f : length == 3 ? lead & 0x0f : lead & 0x07;
        for (size_t k = 1; k < length; ++k) {
            const auto next = static_cast<unsigned char>(value[i + k]);
            if ((next & 0xc0) != 0x80) invalid("Invalid UTF-8 text.");
            code = (code << 6) | (next & 0x3f);
        }
        static constexpr char32_t minimum[] = {0, 0, 0x80, 0x800, 0x10000};
        if (code < minimum[length] || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff))
            invalid("Invalid UTF-8 text.");
        result.push_back(static_cast<wchar_t>(code));
        i += length;
    }
    return result;
}

std::string narrow(std::wstring_view value) {
    std::string result;
    result.reserve(value.size());
    for (const wchar_t wide : value) {
        const auto code = static_cast<char32_t>(wide);
        if (code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff)) invalid("Invalid Unicode text.");
        if (code < 0x80) {
            result += static_cast<char>(code);
        } else if (code < 0x800) {
            result += static_cast<char>(0xc0 | (code >> 6));
            result += static_cast<char>(0x80 | (code & 0x3f));
        } else if (code < 0x10000) {
            result += static_cast<char>(0xe0 | (code >> 12));
            result += static_cast<char>(0x80 | ((code >> 6) & 0x3f));
            result += static_cast<char>(0x80 | (code & 0x3f));
        } else {
            result += static_cast<char>(0xf0 | (code >> 18));
            result += static_cast<char>(0x80 | ((code >> 12) & 0x3f));
            result += static_cast<char>(0x80 | ((code >> 6) & 0x3f));
            result += static_cast<char>(0x80 | (code & 0x3f));
        }
    }
    return result;
}

std::filesystem::path localPath(const std::filesystem::path& input) {
    if (input.empty()) invalid("Choose a regular file on a local drive.");
    auto path = std::filesystem::absolute(input).lexically_normal();
    const auto& name = path.native();
    if (name.size() < 2 || name.size() >= PATH_MAX || !path.has_filename() ||
        std::any_of(name.begin(), name.end(), [](unsigned char c) { return c < 32 || c == 127; }))
        invalid("Choose a regular file on a local drive.");
    return path;
}

std::shared_ptr<void> guardSource(const std::filesystem::path& input) {
    // macOS has no share modes: the descriptor keeps the opened file (inode)
    // available, but cannot stop other programs from writing to it.
    auto file = openSource(localPath(input));
    return std::shared_ptr<void>(new int(file.release()), [](void* p) {
        const auto fd = static_cast<int*>(p);
        if (*fd >= 0) close(*fd);
        delete fd;
    });
}

void checkArchiveSize(const std::shared_ptr<void>& source) { archiveSize(*static_cast<int*>(source.get())); }

void exportFile(const std::filesystem::path& input, const std::string& contents, bool markdown, bool replace) {
    const auto path = localPath(input);
    if (lowerAscii(path.extension().native()) != (markdown ? ".md" : ".txt"))
        invalid("Choose a file name with the correct export extension (.txt or .md).");
    if (contents.size() > maxOutput) invalid("Export exceeds the output limit.");
    const auto parent = parentDirectory(path);
    const auto leaf = path.filename();
    struct stat existing {};
    if (fstatat(parent.get(), leaf.c_str(), &existing, AT_SYMLINK_NOFOLLOW) == 0 && !S_ISREG(existing.st_mode))
        invalid("The export destination is not a regular file. Choose a new file name.");
    char unique[32];
    snprintf(unique, sizeof(unique), "%08x%08x", arc4random(), arc4random());
    const auto temp = std::string(".DocxReader-") + unique + ".tmp";
    FileHandle file(openat(parent.get(), temp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644));
    if (!file) invalid("Cannot create the export file.");
    // Until the final name belongs to the new file, the staging file is removed on failure.
    struct Staging {
        int directory;
        const std::string& name;
        bool armed = true;
        ~Staging() { if (armed) unlinkat(directory, name.c_str(), 0); }
    } staging{parent.get(), temp};
    for (size_t written = 0; written < contents.size();) {
        const auto done = write(file.get(), contents.data() + written, contents.size() - written);
        if (done < 0 && errno == EINTR) continue;
        if (done <= 0) invalid("Could not write the export file.");
        written += static_cast<size_t>(done);
    }
    if (fsync(file.get()) != 0) invalid("Could not write the export file.");
    file.reset();
    // Without `replace` an existing file is never overwritten, as on Windows.
    // With it (the user confirmed "Replace" in the Save panel) the new file
    // takes the name in one atomic step.
    const int moved = replace ? renameat(parent.get(), temp.c_str(), parent.get(), leaf.c_str())
                              : renameatx_np(parent.get(), temp.c_str(), parent.get(), leaf.c_str(), RENAME_EXCL);
    if (moved != 0) invalid("Cannot publish the export file. Choose a new file name.");
    staging.armed = false;
}

void exportNew(const std::filesystem::path& input, const std::string& contents, bool markdown) {
    exportFile(input, contents, markdown, false);
}

const Node* Node::child(Ns space, std::string_view local) const {
    for (size_t i = 0; i < children.size(); ++i) {
        if (i % 32 == 0) package->spend();
        if (children[i].is(space, local)) return &children[i];
    }
    return nullptr;
}

std::string_view Node::attr(std::string_view local, Ns space) const {
    if (!attributes.empty()) package->spend(1 + attributes.size() / 8);
    for (const auto& item : attributes) if (item.ns == space && item.name == local) return item.value;
    return {};
}

Package::Package(const std::filesystem::path& path, std::stop_token stop) : bytes_(readArchive(path, stop)), stop_(stop) {
    checkStop();
    const auto central = canonicalDirectory(bytes_);
    if (!mz_zip_reader_init_mem(&zip_, bytes_.data(), bytes_.size(), MZ_ZIP_FLAG_DO_NOT_SORT_CENTRAL_DIRECTORY)) invalid("Invalid ZIP archive.");
    try {
        uint64_t declared = 0;
        const auto count = mz_zip_reader_get_num_files(&zip_);
        if (mz_zip_is_zip64(&zip_) || count != central.count || zip_.m_central_directory_file_ofs != central.offset ||
            mz_zip_get_central_dir_size(&zip_) != central.size) invalid("Inconsistent ZIP central directory.");
        std::vector<std::pair<size_t, size_t>> ranges;
        ranges.reserve(count);
        for (mz_uint i = 0; i < count; ++i) {
            spend();
            mz_zip_archive_file_stat stat{};
            std::array<char, 1025> name{};
            const auto length = mz_zip_reader_get_filename(&zip_, i, name.data(), static_cast<mz_uint>(name.size()));
            if (!length || length > name.size() || !mz_zip_reader_file_stat(&zip_, i, &stat))
                invalid("Malformed ZIP entry.");
            const std::string_view filename(name.data(), length - 1);
            spend(1 + filename.size() / 32);
            if (!safeEntry(filename) || !entries_.emplace(lowerAscii(filename), i).second)
                invalid("The ZIP contains an unsafe or duplicate entry name.");
            if (!stat.m_is_supported || stat.m_is_encrypted || stat.m_uncomp_size > 128 * MiB ||
                (declared += stat.m_uncomp_size) > 512 * MiB)
                invalid("The ZIP contains unsupported entries or exceeds the expansion limit.");
            if (!validMemberSizes(stat.m_method, stat.m_comp_size, stat.m_uncomp_size))
                invalid("Invalid stored member size.");
            const auto end = localEntryEnd(bytes_, central.offset, stat, filename);
            ranges.emplace_back(static_cast<size_t>(stat.m_local_header_ofs), end);
            if (!mz_zip_validate_file(&zip_, i, MZ_ZIP_FLAG_VALIDATE_HEADERS_ONLY))
                invalid("The ZIP contains malformed entry headers.");
        }
        std::sort(ranges.begin(), ranges.end());
        for (size_t i = 1; i < ranges.size(); ++i)
            if (ranges[i].first < ranges[i - 1].second) invalid("The ZIP contains overlapping entries.");
    } catch (...) {
        mz_zip_reader_end(&zip_);
        throw;
    }
}

Package::~Package() { mz_zip_reader_end(&zip_); }

std::vector<unsigned char> Package::partBytes(const std::string& part) {
    checkStop();
    const auto found = entries_.find(lowerAscii(part));
    mz_zip_archive_file_stat stat{};
    if (found == entries_.end() || !mz_zip_reader_file_stat(&zip_, found->second, &stat) || stat.m_is_directory)
        invalid("A required OOXML part is missing.");
    const auto size = stat.m_uncomp_size;
    if (!size || size > maxPart || size > maxXml - xmlBytes_) invalid("The DOCX exceeds its XML expansion limit.");
    xmlBytes_ += static_cast<size_t>(size);
    spend(1 + (size + stat.m_comp_size) / 32);
    std::vector<unsigned char> bytes(static_cast<size_t>(size));
    if (!mz_zip_reader_extract_to_mem(&zip_, found->second, bytes.data(), bytes.size(), 0))
        invalid("Corrupted compressed data or CRC mismatch in an OOXML part.");
    return bytes;
}

Node Package::xml(const std::string& part) {
    return parseXml(partBytes(part), xmlNodes_, *this);
}

Relations Package::relations(const std::string& part) {
    const auto slash = part.rfind('/');
    auto name = slash == std::string::npos ? std::string("_rels/") + part :
        part.substr(0, slash + 1) + "_rels/" + part.substr(slash + 1);
    name += ".rels";
    if (!entries_.contains(lowerAscii(name))) return {};
    const auto root = xml(name);
    if (!root.is(Ns::Package, "Relationships")) invalid("Invalid OOXML relationships part.");
    Relations result;
    for (const auto& node : root.children) {
        if (!node.is(Ns::Package, "Relationship")) continue;
        const auto id = node.attr("Id", Ns::Unqualified);
        const auto target = node.attr("Target", Ns::Unqualified);
        const auto mode = node.attr("TargetMode", Ns::Unqualified);
        if (id.empty() || id.size() > 256 || target.empty() || target.size() > 8192 ||
            (!mode.empty() && mode != "Internal" && mode != "External") ||
            !result.emplace(id, Relationship{std::string(relationName(node.attr("Type", Ns::Unqualified))),
                                             std::string(target), mode == "External"}).second)
            invalid("Malformed or duplicate OOXML relationship.");
    }
    return result;
}

std::string Package::internal(const std::string& source, const Relationship& rel) const {
    if (rel.external) return {};
    spend(1 + (source.size() + rel.target.size()) / 32);
    std::string_view target = rel.target;
    std::string raw;
    std::string decoded;
    if (target.starts_with('/')) {
        target.remove_prefix(1);
    } else if (auto slash = source.rfind('/'); slash != std::string::npos) {
        raw.assign(source, 0, slash + 1);
        decoded = raw;
    }
    while (!target.empty()) {
        const auto slash = target.find('/');
        const auto segment = target.substr(0, slash);
        if (segment == "..") {
            if (raw.empty() || decoded.empty()) invalid("An OOXML relationship escapes the archive.");
            auto parent = [](std::string& value) {
                const auto previous = value.rfind('/', value.size() > 1 ? value.size() - 2 : 0);
                value.resize(previous == std::string::npos ? 0 : previous + 1);
            };
            parent(raw);
            parent(decoded);
        } else if (segment != ".") {
            const auto unescaped = decode(segment);
            if (!safeSegment(segment) || !safeSegment(unescaped)) invalid("Unsafe OOXML part path.");
            raw.append(segment);
            decoded += unescaped;
            if (slash != std::string_view::npos) { raw += '/'; decoded += '/'; }
        }
        if (slash == std::string_view::npos) break;
        target.remove_prefix(slash + 1);
    }
    if (raw.empty() || raw.ends_with('/') || raw.size() > 1024) invalid("Invalid OOXML part path.");
    if (entries_.contains(lowerAscii(raw))) return raw;
    if (entries_.contains(lowerAscii(decoded))) return decoded;
    return raw;
}

std::string Package::mainPart() {
    const auto rootRelations = relations("");
    const auto main = relatedPart(*this, "", rootRelations, "officeDocument");
    if (main.empty()) invalid("The package does not contain a Word document.");
    const auto types = xml("[Content_Types].xml");
    if (!types.is(Ns::Types, "Types")) invalid("Invalid OOXML content types.");
    for (const auto& node : types.children) {
        spend();
        const bool specific = node.is(Ns::Types, "Override");
        if (!specific && !node.is(Ns::Types, "Default")) continue;
        const auto key = node.attr(specific ? "PartName" : "Extension", Ns::Unqualified);
        const auto value = node.attr("ContentType", Ns::Unqualified);
        if (key.size() > 1025 || value.size() > 1024) invalid("Oversized content type declaration.");
        spend(1 + (key.size() + value.size()) / 32);
        if (specific) overrideTypes_.try_emplace(lowerAscii(key), value);
        else defaultTypes_.insert_or_assign(lowerAscii(key), std::string(value));
    }
    constexpr std::string_view expected = "application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml";
    if (contentType(main) != expected) invalid("Unsupported Word document type.");
    return main;
}

std::string Package::contentType(const std::string& part) const {
    const auto path = lowerAscii(part);
    const auto dot = path.rfind('.');
    spend(1 + path.size() / 32);
    if (const auto it = overrideTypes_.find("/" + path); it != overrideTypes_.end()) return it->second;
    if (dot == std::string::npos) return {};
    const auto it = defaultTypes_.find(path.substr(dot + 1));
    return it == defaultTypes_.end() ? std::string{} : it->second;
}

const Relationship* relation(const Relations& relations, std::string_view id, std::string_view type) {
    if (id.size() > 256) invalid("A relationship identifier exceeds its size limit.");
    const auto found = relations.find(std::string(id));
    if (found == relations.end() || found->second.type != type) return nullptr;
    return &found->second;
}

std::string relatedPart(Package& pkg, const std::string& source, const Relations& relations, std::string_view type) {
    std::string result;
    for (const auto& [id, item] : relations) {
        pkg.spend();
        if (item.type != type || item.external) continue;
        if (!result.empty()) invalid("Duplicate OOXML relationship for a unique part.");
        result = pkg.internal(source, item);
    }
    return result;
}

// Import a deliberately small, inert subset of HTML. Unsupported HTML gets a
// labelled placeholder at the anchor instead of a partial, misleading excerpt.
std::optional<std::string> Package::htmlText(const std::string& part) {
    const auto bytes = partBytes(part);
    // An embedded document that isn't well-formed XML is not imported (upstream
    // returned nothing on any reader failure).
    try {
    XmlReader reader(bytes);
    std::string out;
    bool pendingSpace = false;
    unsigned breaks = 0;
    auto append = [&](std::string_view value) {
        if (value.size() > maxOutput - out.size()) invalid("Embedded text exceeds the output limit.");
        out.append(value);
    };
    XmlReader::Type type;
    while ((type = reader.read()) != XmlReader::End) {
        spend();
        if (type == XmlReader::Element || type == XmlReader::EndElement) {
            const auto name = lowerAscii(reader.localName());
            if (type == XmlReader::Element) {
                const unsigned attributes = reader.attributeCount();
                // Attributes can change visibility, supply alt text or a target.
                // Only namespace declarations and language are irrelevant here.
                if (attributes) {
                    reader.moveToFirstAttribute();
                    for (unsigned i = 0; i < attributes; ++i) {
                        spend();
                        if (reader.xmlNamespace() != Ns::NamespaceDeclaration && reader.localName() != "lang")
                            return {};
                        if (i + 1 < attributes) reader.moveToNextAttribute();
                    }
                    reader.moveToElement();
                }
            }
            if (name == "br") {
                if (type == XmlReader::Element) { append("\n"); pendingSpace = false; }
            } else if (name == "p" || name == "div" ||
                       (name.size() == 2 && name[0] == 'h' && name[1] >= '1' && name[1] <= '6')) {
                if (!out.empty()) breaks = 2;
            } else if (name != "html" && name != "body" && name != "span" &&
                       name != "b" && name != "i" && name != "strong" && name != "em" && name != "u") return {};
        } else if (type == XmlReader::Text || type == XmlReader::Whitespace) {
            const std::string text(reader.value());
            spend(1 + text.size() / 32);
            for (const char c : text) {
                if (c == ' ' || c == '\t' || c == '\n' || c == '\r') { pendingSpace = true; continue; }
                if (breaks) append("\n\n");
                else if (pendingSpace && !out.empty() && out.back() != '\n') append(" ");
                breaks = 0;
                pendingSpace = false;
                append(std::string_view(&c, 1));
            }
        }
    }
    return out;
    } catch (const std::runtime_error& error) {
        // Limits and cancellation still stop the whole read; only XML errors are local.
        if (std::string_view(error.what()).starts_with("Invalid or unsupported XML")) return {};
        throw;
    }
}

}

