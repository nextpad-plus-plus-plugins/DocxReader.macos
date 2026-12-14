// Tests for the macOS port of the engine: where libxml2 and POSIX replace
// XmlLite and Win32 (src/engine/package.cpp). Fixtures: tests/fixtures.py --port.
#include "package.h"
#include <cstdio>
#include <iostream>
#include <stdexcept>

namespace {
int checks = 0, failures = 0;
void check(bool condition, const char* what) {
    ++checks;
    if (!condition) { ++failures; std::cout << "FAIL " << what << '\n'; }
}
bool has(const std::string& text, std::string_view token) { return text.find(token) != std::string::npos; }
std::string error(auto&& action) {
    try { action(); } catch (const std::runtime_error& e) { return e.what(); }
    return {};
}
}

int main(int argc, char** argv) {
    if (argc != 2) { std::cout << "usage: docx-port <fixtures>\n"; return 2; }
    const std::filesystem::path dir(argv[1]);

    // mc:AlternateContent: a Choice is used only when its Requires prefix is bound
    // (on the element or an ancestor) to a supported namespace. This depends on
    // namespace declarations being reported as attributes, as XmlLite does.
    const auto root = docx::read(dir / "choice-root.docx").preview;
    check(has(root, "ChoiceText") && !has(root, "FallbackText"), "Choice with a prefix bound on the root");
    const auto unknown = docx::read(dir / "choice-unknown.docx").preview;
    check(has(unknown, "FallbackText") && !has(unknown, "ChoiceText"), "Fallback for an unsupported namespace");
    const auto local = docx::read(dir / "choice-local.docx").preview;
    check(has(local, "ChoiceText") && !has(local, "FallbackText"), "Choice with a prefix bound on the Choice itself");

    check(docx::read(dir / "utf16.docx").preview == "Sixteen \xC5\xBElu\xC5\xA5ou\xC4\x8Dk\xC3\xBD\n", "UTF-16 part");
    const auto cdata = docx::read(dir / "cdata.docx").preview;
    check(has(cdata, "Cdata <kept> & text"), "CDATA text");
    check(has(cdata, "A   B"), "whitespace-only w:t kept");
    check(has(error([&] { docx::read(dir / "bad-utf8.docx"); }), "Invalid or unsupported XML"), "invalid UTF-8 rejected");

    // UTF-8 <-> wchar_t (UTF-32 on macOS).
    const std::string sample = "A\xC5\xBE\xE2\x82\xAC\xF0\x9F\x90\x8E";  // A ž € 🐎
    check(docx::widen(sample) == L"Až€\U0001F40E", "widen");
    check(docx::narrow(docx::widen(sample)) == sample, "narrow(widen())");
    for (const char* bad : {"\xC0\x80", "\xED\xA0\x80", "\xF4\x90\x80\x80", "\xE2\x82", "\x80", "\xF8\x88\x80\x80\x80"})
        check(has(error([&] { docx::widen(bad); }), "Invalid UTF-8"), "malformed UTF-8 rejected");
    check(has(error([&] { docx::narrow(std::wstring(1, static_cast<wchar_t>(0xD800))); }), "Invalid Unicode"), "surrogate rejected");
    check(has(error([&] { docx::narrow(std::wstring(1, static_cast<wchar_t>(0x110000))); }), "Invalid Unicode"), "out of range rejected");

    // Paths: control characters and empty paths are refused; relative paths become absolute.
    check(!error([] { docx::localPath("/tmp/a\nb.docx"); }).empty(), "control character in a path");
    check(!error([] { docx::localPath(""); }).empty(), "empty path");
    check(docx::localPath("x.docx").is_absolute(), "relative path made absolute");
    // A folder can't be read as a DOCX.
    check(!error([&] { docx::read(dir); }).empty(), "folder rejected");

    std::cout << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
