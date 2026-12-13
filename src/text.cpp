#include "text.h"

#include "util.h"

#include <windows.h>

#include <cwctype>

namespace ldw {

bool read_text_file(const std::wstring & path, std::string & text, std::string & error) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        error = "cannot open " + narrow(path);
        return false;
    }
    LARGE_INTEGER size;
    GetFileSizeEx(h, &size);
    if (size.QuadPart > 64LL * 1024 * 1024) {
        CloseHandle(h);
        error = "text file over 64 MB: " + narrow(path);
        return false;
    }
    std::string raw((size_t) size.QuadPart, '\0');
    DWORD got = 0;
    bool ok = raw.empty() || (ReadFile(h, raw.data(), (DWORD) raw.size(), &got, nullptr) && got == raw.size());
    CloseHandle(h);
    if (!ok) {
        error = "cannot read " + narrow(path);
        return false;
    }
    if (raw.size() >= 2 && (unsigned char) raw[0] == 0xFF && (unsigned char) raw[1] == 0xFE) {
        std::wstring w((raw.size() - 2) / 2, L'\0');
        memcpy(w.data(), raw.data() + 2, w.size() * 2);
        text = narrow(w);
        return true;
    }
    if (raw.size() >= 2 && (unsigned char) raw[0] == 0xFE && (unsigned char) raw[1] == 0xFF) {
        std::wstring w((raw.size() - 2) / 2, L'\0');
        for (size_t i = 0; i < w.size(); ++i)
            w[i] = (wchar_t) (((unsigned char) raw[2 + 2 * i] << 8) | (unsigned char) raw[3 + 2 * i]);
        text = narrow(w);
        return true;
    }
    if (raw.size() >= 3 && raw.compare(0, 3, "\xEF\xBB\xBF") == 0) raw.erase(0, 3);
    if (raw.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw.data(), (int) raw.size(), nullptr, 0) > 0) {
        text = raw;
        return true;
    }
    // Not UTF-8: the ANSI code page of the system (the process code page is UTF-8, so ask for the system one).
    UINT acp = 1252;
    wchar_t buf[8];
    if (GetLocaleInfoW(LOCALE_SYSTEM_DEFAULT, LOCALE_IDEFAULTANSICODEPAGE, buf, 8) > 0) acp = (UINT) _wtoi(buf);
    int n = MultiByteToWideChar(acp, 0, raw.data(), (int) raw.size(), nullptr, 0);
    std::wstring w((size_t) n, L'\0');
    MultiByteToWideChar(acp, 0, raw.data(), (int) raw.size(), w.data(), n);
    text = narrow(w);
    logf("read %s as code page %u (not UTF-8)", narrow(path).c_str(), acp);
    return true;
}

namespace {

bool is_space(wchar_t c) {
    return c == L' ' || c == L'\t' || c == 0xA0 || c == L'\r';
}

std::wstring trim(const std::wstring & s) {
    size_t a = 0, b = s.size();
    while (a < b && (is_space(s[a]) || s[a] == L'\n')) ++a;
    while (b > a && (is_space(s[b - 1]) || s[b - 1] == L'\n')) --b;
    return s.substr(a, b - a);
}

bool is_terminal(wchar_t c) {
    return c == L'.' || c == L'!' || c == L'?' || c == 0x2026;
}

bool is_clause(wchar_t c) {
    return c == L',' || c == L';' || c == L':' || c == 0x2014 || c == 0x2013;
}

// "т.е." / "г." / "3.5" / initials: a period that does not end a sentence.
bool period_is_abbreviation(const std::wstring & s, size_t i) {
    if (s[i] != L'.') return false;
    if (i + 1 < s.size() && std::iswdigit(s[i + 1]) && i > 0 && std::iswdigit(s[i - 1])) return true;  // 3.5
    size_t j = i;
    while (j > 0 && IsCharAlphaW(s[j - 1])) --j;
    const size_t word = i - j;
    if (word == 1 && IsCharUpperW(s[j])) return true;  // initials "А. С."
    // the next non-space character is lowercase: not a sentence end
    size_t k = i + 1;
    while (k < s.size() && is_space(s[k])) ++k;
    if (k < s.size() && IsCharLowerW(s[k])) return true;
    return false;
}

void push_cut(std::vector<Piece> & out, std::wstring sentence, int pause_ms, size_t max_chars) {
    sentence = trim(sentence);
    while (sentence.size() > max_chars) {
        size_t cut = std::wstring::npos;
        for (size_t i = max_chars; i > max_chars / 3; --i)
            if (is_clause(sentence[i - 1])) {
                cut = i;
                break;
            }
        int pause = 150;
        if (cut == std::wstring::npos) {
            for (size_t i = max_chars; i > 0; --i)
                if (sentence[i - 1] == L' ') {
                    cut = i;
                    break;
                }
            pause = 0;
        }
        if (cut == std::wstring::npos) cut = max_chars;
        std::wstring head = trim(sentence.substr(0, cut));
        if (!head.empty()) out.push_back({narrow(head), pause});
        sentence = trim(sentence.substr(cut));
    }
    if (!sentence.empty()) out.push_back({narrow(sentence), pause_ms});
}

}  // namespace

std::vector<Piece> split_sentences(const std::string & utf8, size_t max_chars) {
    std::wstring s = widen(utf8);
    std::vector<Piece> out;
    // Paragraphs: blank lines. Inside a paragraph, single line breaks join (hard wrap), keeping a line-end hyphen.
    std::vector<std::wstring> paragraphs;
    std::wstring cur;
    size_t i = 0;
    while (i <= s.size()) {
        size_t nl = s.find(L'\n', i);
        if (nl == std::wstring::npos) nl = s.size();
        std::wstring line = trim(s.substr(i, nl - i));
        if (line.empty()) {
            if (!trim(cur).empty()) paragraphs.push_back(cur);
            cur.clear();
        } else if (cur.empty()) {
            cur = line;
        } else if (cur.back() == L'-' && cur.size() > 1 && IsCharAlphaW(cur[cur.size() - 2])) {
            cur += line;  // "по-" + "русски"
        } else if (is_terminal(cur.back())) {
            cur += L'\n' + line;  // a line that ends a sentence: keep the break as a sentence end
        } else {
            cur += L' ' + line;
        }
        i = nl + 1;
    }
    if (!trim(cur).empty()) paragraphs.push_back(cur);

    for (size_t p = 0; p < paragraphs.size(); ++p) {
        const std::wstring & para = paragraphs[p];
        std::wstring sentence;
        const size_t first_piece = out.size();
        for (size_t k = 0; k < para.size(); ++k) {
            wchar_t c = para[k];
            if (c == L'\n') {
                push_cut(out, sentence, 500, max_chars);
                sentence.clear();
                continue;
            }
            sentence += c;
            if (is_terminal(c)) {
                // a run of terminal marks and closing quotes/brackets belongs to the sentence
                while (k + 1 < para.size() && (is_terminal(para[k + 1]) || para[k + 1] == L'"' || para[k + 1] == 0xBB ||
                                               para[k + 1] == L')' || para[k + 1] == 0x201D))
                    sentence += para[++k];
                if (c == L'.' && period_is_abbreviation(para, k)) continue;
                if (k + 1 < para.size() && !is_space(para[k + 1])) continue;  // "example.com", "1.2"
                push_cut(out, sentence, 500, max_chars);
                sentence.clear();
            }
        }
        push_cut(out, sentence, 500, max_chars);
        if (out.size() > first_piece) out.back().pause_ms = 900;
    }
    if (!out.empty()) out.back().pause_ms = 0;
    return out;
}

}  // namespace ldw
