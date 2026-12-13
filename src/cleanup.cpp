// Port of TextCleanup.swift and parts of Replacements.swift from Live Dictate for macOS
// (https://github.com/amx-community/live-dictate, MIT). See cleanup.h.
//
// Swift works on Characters (grapheme clusters); here the text is UTF-16 and walked by code point, a combining mark
// staying with the word it follows. Letters, digits and case come from Windows (GetStringTypeW, LCMapStringEx with the
// invariant locale), so the result does not depend on the user's locale.
#include "cleanup.h"

#include "resource_ids_cleanup.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <set>

namespace ldw {

namespace {

std::wstring to_wide(const std::string & s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), nullptr, 0);
    std::wstring w((size_t) n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), w.data(), n);
    return w;
}

std::string to_utf8(const std::wstring & w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int) w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t) n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int) w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

// The code point at `i` and its length in UTF-16 units (a lone surrogate is itself, length 1).
char32_t cp_at(const std::wstring & s, size_t i, size_t * len) {
    const wchar_t c = s[i];
    if (c >= 0xD800 && c <= 0xDBFF && i + 1 < s.size() && s[i + 1] >= 0xDC00 && s[i + 1] <= 0xDFFF) {
        *len = 2;
        return 0x10000 + (((char32_t) c - 0xD800) << 10) + ((char32_t) s[i + 1] - 0xDC00);
    }
    *len = 1;
    return (char32_t) c;
}

WORD ctype1(char32_t cp) {
    if (cp > 0xFFFF) return 0;  // outside the BMP: emoji and the like, never a letter here
    WORD t = 0;
    const wchar_t c = (wchar_t) cp;
    return GetStringTypeW(CT_CTYPE1, &c, 1, &t) ? t : 0;
}

// Combining marks: part of the Character they follow in Swift, so part of the word here.
bool is_mark(char32_t c) {
    return (c >= 0x0300 && c <= 0x036F) || (c >= 0x0483 && c <= 0x0489) || (c >= 0x1AB0 && c <= 0x1AFF) ||
           (c >= 0x1DC0 && c <= 0x1DFF) || (c >= 0x20D0 && c <= 0x20FF) || (c >= 0xFE20 && c <= 0xFE2F);
}

bool is_word_char(char32_t c) {
    return (ctype1(c) & (C1_ALPHA | C1_DIGIT)) != 0;
}

bool is_upper(char32_t c) {
    return (ctype1(c) & C1_UPPER) != 0;
}

bool is_lower(char32_t c) {
    return (ctype1(c) & C1_LOWER) != 0;
}

// Unicode White_Space (Swift's Character.isWhitespace).
bool is_space(wchar_t c) {
    return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) ||
           c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}

// CharacterSet.whitespaces: general category Zs and the tab (what a rule field and a TSV column are trimmed by).
bool is_zs_or_tab(wchar_t c) {
    return c == 0x09 || c == 0x20 || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) || c == 0x202F ||
           c == 0x205F || c == 0x3000;
}

// Swift's Character.isNewline (what parseTSV splits lines at).
bool is_newline(wchar_t c) {
    return c == 0x0A || c == 0x0B || c == 0x0C || c == 0x0D || c == 0x85 || c == 0x2028 || c == 0x2029;
}

std::wstring map_case(const std::wstring & s, DWORD flag) {
    if (s.empty()) return s;
    int n = LCMapStringEx(LOCALE_NAME_INVARIANT, flag, s.data(), (int) s.size(), nullptr, 0, nullptr, nullptr, 0);
    if (n <= 0) return s;
    std::wstring out((size_t) n, L'\0');
    LCMapStringEx(LOCALE_NAME_INVARIANT, flag, s.data(), (int) s.size(), out.data(), n, nullptr, nullptr, 0);
    return out;
}

std::wstring lower(const std::wstring & s) {
    return map_case(s, LCMAP_LOWERCASE);
}

// The first code point upper-cased, the rest as it is.
std::wstring upper_first(const std::wstring & s) {
    if (s.empty()) return s;
    size_t len = 0;
    cp_at(s, 0, &len);
    return map_case(s.substr(0, len), LCMAP_UPPERCASE) + s.substr(len);
}

char32_t first_cp(const std::wstring & s) {
    size_t len = 0;
    return s.empty() ? 0 : cp_at(s, 0, &len);
}

std::wstring trim_zs(const std::wstring & s) {
    size_t a = 0, b = s.size();
    while (a < b && is_zs_or_tab(s[a])) ++a;
    while (b > a && is_zs_or_tab(s[b - 1])) --b;
    return s.substr(a, b - a);
}

bool all_space(const std::wstring & s) {
    return std::all_of(s.begin(), s.end(), [](wchar_t c) { return is_space(c); });
}

bool contains_any(const std::wstring & s, const wchar_t * set) {
    return s.find_first_of(set) != std::wstring::npos;
}

const wchar_t * const kSentenceEnds = L".!?…";

// The text cut into words and what lies between them. A word is letters and digits, with an apostrophe between
// letters kept inside (GitHub'е is one word); a hyphen, spaces and punctuation are separators.
struct WordSpans {
    struct Word {
        size_t begin, end;
        std::wstring key;
    };
    std::wstring text;
    std::vector<Word> words;

    explicit WordSpans(std::wstring t) : text(std::move(t)) {
        size_t i = 0;
        const size_t n = text.size();
        while (i < n) {
            size_t len = 0;
            if (!is_word_char(cp_at(text, i, &len))) {
                i += len;
                continue;
            }
            size_t j = i + len;
            while (j < n) {
                size_t l2 = 0;
                const char32_t c = cp_at(text, j, &l2);
                if (is_word_char(c) || is_mark(c)) {
                    j += l2;
                    continue;
                }
                // An apostrophe between letters stays inside the word.
                if ((c == U'\'' || c == U'’') && j + l2 < n) {
                    size_t l3 = 0;
                    if (is_word_char(cp_at(text, j + l2, &l3))) {
                        j += l2;
                        continue;
                    }
                }
                break;
            }
            words.push_back({i, j, key(text.substr(i, j - i))});
            i = j;
        }
    }

    // Lowercase, ё read as е.
    static std::wstring key(const std::wstring & s) {
        std::wstring k = lower(s);
        for (auto & c : k)
            if (c == L'ё') c = L'е';
        return k;
    }

    // What lies between word `i` and word `i + 1`.
    std::wstring gap(size_t i) const { return text.substr(words[i].end, words[i + 1].begin - words[i].end); }
    std::wstring word_text(size_t i) const { return text.substr(words[i].begin, words[i].end - words[i].begin); }
};

std::vector<std::wstring> keys_of(const std::wstring & s) {
    WordSpans w(s);
    std::vector<std::wstring> out;
    for (const auto & x : w.words) out.push_back(x.key);
    return out;
}

// A lowercase target ("pull request") takes a capital when the word it replaces had one (a sentence start); a target
// with capitals (GitHub, JSON) stays as written.
std::wstring cased(const std::wstring & target, const std::wstring & source) {
    if (target.empty() || source.empty() || target != lower(target) || !is_upper(first_cp(source))) return target;
    return upper_first(target);
}

std::vector<std::vector<std::wstring>> sorted_keys(const std::vector<std::string> & list) {
    std::vector<std::vector<std::wstring>> out;
    for (const auto & s : list) {
        auto k = keys_of(to_wide(s));
        if (!k.empty()) out.push_back(std::move(k));
    }
    std::stable_sort(out.begin(), out.end(), [](const auto & a, const auto & b) { return a.size() > b.size(); });
    return out;
}

// Doubled on purpose: never taken for a stutter.
const std::set<std::wstring> & keep_repeats() {
    static const std::set<std::wstring> s = {
        L"да", L"нет", L"так", L"очень", L"много", L"долго", L"ну", L"чуть", L"еле", L"тихо", L"давно", L"быстро",
        L"скорее", L"скорей", L"едва", L"мало", L"вот", L"ой", L"ах", L"ха", L"хи", L"точно", L"конечно", L"пока",
        L"иди", L"давай", L"ладно", L"хорошо"};
    return s;
}

// Number words: «один один ноль два» is a number, not a stutter.
const std::set<std::wstring> & number_words() {
    static const std::set<std::wstring> s = {
        L"ноль", L"нуль", L"один", L"одна", L"одно", L"два", L"две", L"три", L"четыре", L"пять", L"шесть", L"семь",
        L"восемь", L"девять", L"десять", L"одиннадцать", L"двенадцать", L"тринадцать", L"четырнадцать",
        L"пятнадцать", L"шестнадцать", L"семнадцать", L"восемнадцать", L"девятнадцать", L"двадцать", L"тридцать",
        L"сорок", L"пятьдесят", L"шестьдесят", L"семьдесят", L"восемьдесят", L"девяносто", L"сто", L"двести",
        L"триста", L"четыреста", L"пятьсот", L"шестьсот", L"семьсот", L"восемьсот", L"девятьсот", L"тысяча",
        L"тысячи", L"тысяч", L"миллион", L"раз"};
    return s;
}

// Set phrases that begin with a filler word: kept whole at a sentence start.
const std::vector<std::vector<std::wstring>> & keep_phrases() {
    static const std::vector<std::vector<std::wstring>> p = [] {
        std::vector<std::vector<std::wstring>> out;
        for (const wchar_t * s : {L"как бы то ни было", L"вот так", L"вот это да", L"вот именно", L"ну и что", L"ну да",
                                  L"ну нет", L"ну конечно", L"ну хорошо", L"ну ладно", L"как бы это сказать",
                                  L"типа того", L"ну ну", L"значит так"})
            out.push_back(keys_of(s));
        return out;
    }();
    return p;
}

// The text without words [i, i + n), the separators around them merged, and the next word capitalized when the
// removed words began a sentence with a capital.
std::wstring cut(const WordSpans & s, size_t i, size_t n) {
    const std::wstring & t = s.text;
    const auto & w = s.words;
    const size_t last = i + n - 1;
    const wchar_t * strong = L".!?…:;";
    const bool capital = is_upper(first_cp(s.word_text(i)));
    auto capitalized = [&](const std::wstring & rest) {
        if (!capital || rest.empty() || !is_lower(first_cp(rest))) return rest;
        return upper_first(rest);
    };
    auto drop_space_comma = [](const std::wstring & x) {
        size_t k = 0;
        while (k < x.size() && (is_space(x[k]) || x[k] == L',')) ++k;
        return x.substr(k);
    };
    if (last + 1 >= w.size()) {
        // At the end: the separator before goes, the trailing punctuation stays (nothing at all when no word is left).
        if (i == 0) return {};
        return t.substr(0, w[i - 1].end) + drop_space_comma(t.substr(w[last].end));
    }
    const std::wstring rest = t.substr(w[last + 1].begin);
    if (i == 0) {
        // At the very start: what precedes stays (a quote), what follows goes (", ").
        return t.substr(0, w[i].begin) + capitalized(rest);
    }
    const std::wstring left = s.gap(i - 1), right = s.gap(last);
    std::wstring separator;
    if (contains_any(right, strong)) separator = drop_space_comma(right);
    else if (contains_any(left, strong)) separator = left;
    else separator = L" ";
    const bool sentence_start = contains_any(left, kSentenceEnds);
    return t.substr(0, w[i - 1].end) + separator + (sentence_start ? capitalized(rest) : rest);
}

enum class Rule { anywhere, sentence_start };

// Removes each occurrence of a sequence in `list` (longest first) where `rule` allows.
std::wstring remove_fillers(const std::vector<std::vector<std::wstring>> & list, Rule rule, const std::wstring & text) {
    if (list.empty()) return text;
    std::wstring t = text;
    bool changed = true;
    while (changed) {
        changed = false;
        const WordSpans s(t);
        const auto & w = s.words;
        for (size_t i = 0; i < w.size(); ++i) {
            const bool at_start = i == 0 || contains_any(s.gap(i - 1), kSentenceEnds);
            if (rule == Rule::sentence_start && !at_start) continue;
            if (rule == Rule::sentence_start) {
                bool kept = false;
                for (const auto & p : keep_phrases()) {
                    if (i + p.size() > w.size()) continue;
                    bool all = true;
                    for (size_t k = 0; k < p.size() && all; ++k) all = w[i + k].key == p[k];
                    if (all) {
                        kept = true;
                        break;
                    }
                }
                if (kept) continue;
            }
            size_t n = 0;
            // The longest sequence that matches here and is not joined by a hyphen to a word around it («Ну-ка»,
            // «Вот-вот», "well-known" are words of their own).
            for (const auto & seq : list) {
                if (i + seq.size() > w.size()) continue;
                bool ok = true;
                for (size_t k = 0; k < seq.size() && ok; ++k) {
                    ok = w[i + k].key == seq[k];
                    if (ok && k > 0) {
                        const std::wstring g = s.gap(i + k - 1);
                        ok = std::all_of(g.begin(), g.end(), [](wchar_t c) { return is_space(c) || c == L'-' || c == L','; });
                    }
                }
                if (!ok) continue;
                const std::wstring before = i > 0 ? s.gap(i - 1) : std::wstring();
                const std::wstring after = i + seq.size() < w.size() ? s.gap(i + seq.size() - 1) : std::wstring();
                if ((!before.empty() && before.back() == L'-') || (!after.empty() && after.front() == L'-')) continue;
                n = seq.size();
                break;
            }
            // A leading filler needs words after it in the same sentence (a lone «Ну.» stays).
            if (n > 0 && rule == Rule::sentence_start) {
                const size_t next = i + n;
                if (next >= w.size() || contains_any(s.gap(next - 1), kSentenceEnds)) n = 0;
            }
            if (n > 0) {
                t = cut(s, i, n);
                changed = true;
                break;
            }
        }
    }
    return t;
}

bool has_cyrillic(const std::wstring & s) {
    return std::any_of(s.begin(), s.end(), [](wchar_t c) { return c >= 0x0400 && c <= 0x04FF; });
}

// «я я думаю» -> «я думаю»: a Russian word said twice in a row, with nothing but a space or a comma between, keeps its
// first copy. Not numbers («один один ноль два»), not reduplications said on purpose («чуть чуть», «да да»), not
// English ("had had").
std::wstring remove_repeats(const std::wstring & text) {
    std::wstring t = text;
    bool changed = true;
    while (changed) {
        changed = false;
        const WordSpans s(t);
        for (size_t i = 0; i + 1 < s.words.size(); ++i) {
            const auto & a = s.words[i];
            const auto & b = s.words[i + 1];
            if (a.key != b.key || keep_repeats().count(a.key) || number_words().count(a.key) || !has_cyrillic(a.key))
                continue;
            const std::wstring g = s.gap(i);
            if (!std::all_of(g.begin(), g.end(), [](wchar_t c) { return is_space(c) || c == L','; })) continue;
            t = t.substr(0, a.end) + t.substr(b.end);
            changed = true;
            break;
        }
    }
    return t;
}

std::vector<ReplacementRule> rules_from_resource(int id) {
    HMODULE module = GetModuleHandleW(nullptr);
    HRSRC r = FindResourceW(module, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10) /* RT_RCDATA */);
    if (!r) return {};
    HGLOBAL h = LoadResource(module, r);
    const void * p = h ? LockResource(h) : nullptr;
    const DWORD n = SizeofResource(module, r);
    if (!p || n == 0) return {};
    return parse_rules_tsv(std::string((const char *) p, n));
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// Rules and their TSV

std::string clean_rule_field(const std::string & s) {
    const std::wstring w = to_wide(s);
    std::wstring out;
    for (size_t i = 0; i < w.size();) {
        size_t len = 0;
        const char32_t u = cp_at(w, i, &len);
        switch (u) {
            case 0x09: case 0x0A: case 0x0D: case 0x0B: case 0x0C: case 0x85: case 0x2028: case 0x2029:
                out += L' ';
                break;
            default:
                if (u <= 0x1F || (u >= 0x7F && u <= 0x9F)) break;
                if (u == 0x200E || u == 0x200F || u == 0x061C || (u >= 0x202A && u <= 0x202E) || (u >= 0x2066 && u <= 0x2069))
                    break;
                out.append(w, i, len);
        }
        i += len;
    }
    return to_utf8(trim_zs(out));
}

ReplacementRule make_rule(const std::string & from, const std::string & to, bool enabled) {
    return ReplacementRule{clean_rule_field(from), clean_rule_field(to), enabled};
}

bool rule_valid(const ReplacementRule & r) {
    return !r.from.empty() && !r.to.empty();
}

std::vector<ReplacementRule> parse_rules_tsv(const std::string & utf8) {
    std::wstring text = to_wide(utf8);
    if (!text.empty() && text[0] == 0xFEFF) text.erase(0, 1);
    std::vector<ReplacementRule> out;
    size_t i = 0;
    while (i < text.size()) {
        size_t j = i;
        while (j < text.size() && !is_newline(text[j])) ++j;
        const std::wstring line = text.substr(i, j - i);
        i = j;
        while (i < text.size() && is_newline(text[i])) ++i;  // empty lines are skipped, as Swift's split does
        if (line.empty()) continue;
        const std::wstring trimmed = trim_zs(line);
        if (!trimmed.empty() && trimmed[0] == L'#') continue;
        std::vector<std::wstring> cols;
        size_t a = 0;
        for (;;) {
            size_t tab = line.find(L'\t', a);
            cols.push_back(trim_zs(line.substr(a, tab == std::wstring::npos ? std::wstring::npos : tab - a)));
            if (tab == std::wstring::npos) break;
            a = tab + 1;
        }
        if (cols.size() < 2) continue;
        ReplacementRule r = make_rule(to_utf8(cols[0]), to_utf8(cols[1]), !(cols.size() >= 3 && cols[2] == L"off"));
        if (rule_valid(r)) out.push_back(std::move(r));
    }
    return out;
}

std::string rules_tsv(const std::vector<ReplacementRule> & rules) {
    std::string out;
    for (const auto & r : rules) out += r.from + "\t" + r.to + (r.enabled ? "" : "\toff") + "\n";
    return out;
}

std::vector<ReplacementRule> load_rules_file(const std::wstring & path) {
    FILE * f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return {};
    std::string data;
    char buf[65536];
    size_t got;
    while ((got = fread(buf, 1, sizeof(buf), f)) > 0) data.append(buf, got);
    fclose(f);
    return parse_rules_tsv(data);
}

// ---------------------------------------------------------------------------------------------------------------
// Replacements

Replacements::Replacements(const std::vector<ReplacementRule> & builtin, const std::vector<ReplacementRule> & user) {
    std::map<std::wstring, ReplacementRule> by_key;
    std::vector<std::wstring> order;
    auto add = [&](const ReplacementRule & r) {
        std::wstring k;
        for (const auto & x : keys_of(to_wide(r.from))) k += (k.empty() ? L"" : L" ") + x;
        if (k.empty()) return;
        if (!by_key.count(k)) order.push_back(k);
        by_key[k] = r;
    };
    for (const auto & r : builtin) add(r);
    for (const auto & r : user) add(r);
    for (const auto & k : order) {
        const ReplacementRule & r = by_key[k];
        if (!r.enabled) continue;
        Entry e;
        size_t a = 0;
        for (;;) {
            size_t sp = k.find(L' ', a);
            e.words.push_back(k.substr(a, sp == std::wstring::npos ? std::wstring::npos : sp - a));
            if (sp == std::wstring::npos) break;
            a = sp + 1;
        }
        e.to = to_wide(r.to);
        entries_[e.words[0]].push_back(std::move(e));
        ++count_;
    }
    for (auto & kv : entries_)
        std::stable_sort(kv.second.begin(), kv.second.end(),
                         [](const Entry & a, const Entry & b) { return a.words.size() > b.words.size(); });
}

std::string Replacements::apply(const std::string & utf8) const {
    if (entries_.empty()) return utf8;
    const WordSpans s(to_wide(utf8));
    const auto & w = s.words;
    const std::wstring & text = s.text;
    std::wstring out;
    size_t cursor = 0;
    size_t i = 0;
    while (i < w.size()) {
        const Entry * matched = nullptr;
        auto it = entries_.find(w[i].key);
        if (it != entries_.end()) {
            for (const auto & e : it->second) {
                if (i + e.words.size() > w.size()) continue;
                bool ok = true;
                for (size_t k = 1; k < e.words.size(); ++k) {
                    // Words of one rule are next to each other: spaces, or one hyphen.
                    const std::wstring gap = s.gap(i + k - 1);
                    if (w[i + k].key != e.words[k] || !(all_space(gap) || gap == L"-")) {
                        ok = false;
                        break;
                    }
                }
                if (ok) {
                    matched = &e;
                    break;
                }
            }
        }
        if (!matched) {
            ++i;
            continue;
        }
        const size_t n = matched->words.size();
        out += text.substr(cursor, w[i].begin - cursor);
        out += cased(matched->to, s.word_text(i));
        cursor = w[i + n - 1].end;
        i += n;
    }
    out += text.substr(cursor);
    return to_utf8(out);
}

// ---------------------------------------------------------------------------------------------------------------
// Fillers

// Not among them: «как бы» (at a start it is as often a question: «Как бы мне успеть?»), "well" and "like" ("Well
// done.", "Like I said"). The list is editable.
const std::vector<std::string> & FillerRemoval::default_leading() {
    static const std::vector<std::string> v = {"ну", "вот", "типа", "короче", "так сказать", "в общем", "значит", "so",
                                               "you know"};
    return v;
}

// Sounds that are not words. Not «мм» (millimetres) nor «эм» (the letter M, «эм ди файл»).
const std::vector<std::string> & FillerRemoval::default_hesitations() {
    static const std::vector<std::string> v = {"э",   "ээ",  "эээ", "э-э", "э-э-э", "эмм", "ммм",  "м-м", "м-м-м",
                                               "хм",  "а-а", "um",  "umm", "uh",    "uhm", "erm", "hmm"};
    return v;
}

std::string FillerRemoval::apply(const std::string & utf8) const {
    std::wstring t = to_wide(utf8);
    // Hesitations, written with a hyphen («м-м») or not, are matched as word sequences too.
    t = remove_fillers(sorted_keys(hesitations), Rule::anywhere, t);
    t = remove_fillers(sorted_keys(leading), Rule::sentence_start, t);
    return to_utf8(remove_repeats(t));
}

std::string TextCleanup::apply(const std::string & text) const {
    std::string t = replacements.apply(text);
    if (fillers_on) t = fillers.apply(t);
    return t;
}

// ---------------------------------------------------------------------------------------------------------------
// Built-in tables and settings

const std::vector<ReplacementRule> & builtin_rules() {
    static const std::vector<ReplacementRule> r = rules_from_resource(IDR_REPL_RU);
    return r;
}

const std::vector<ReplacementRule> & builtin_common_rules() {
    static const std::vector<ReplacementRule> r = rules_from_resource(IDR_REPL_RU_COMMON);
    return r;
}

TextCleanup CleanupSettings::make(const std::vector<ReplacementRule> & user_rules) const {
    return make(user_rules, builtin_rules(), builtin_common_rules());
}

TextCleanup CleanupSettings::make(const std::vector<ReplacementRule> & user_rules,
                                  const std::vector<ReplacementRule> & builtin_table,
                                  const std::vector<ReplacementRule> & common_table) const {
    std::vector<ReplacementRule> base;
    if (builtin) base = builtin_table;
    if (builtin && builtin_common) base.insert(base.end(), common_table.begin(), common_table.end());
    TextCleanup c;
    c.replacements = Replacements(base, user_rules);
    c.fillers_on = fillers;
    c.fillers.leading = leading;
    c.fillers.hesitations = hesitations;
    return c;
}

TextCleanup command_line_cleanup() {
    TextCleanup c;
    c.replacements = Replacements(builtin_rules());
    return c;
}

}  // namespace ldw
