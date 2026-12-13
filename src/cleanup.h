// What a transcript goes through before it is typed or written: the replacement table (Russian IT speech recognized
// in Cyrillic -> its usual written form), then, when switched on, filler removal. Pure text in, text out.
//
// Port of TextCleanup.swift (LiveDictateLogic) and the BuiltInReplacements / CleanupSettings parts of
// Replacements.swift (LiveDictateCore) from Live Dictate for macOS (https://github.com/amx-community/live-dictate,
// MIT). The rules are the same; strings are UTF-8 at the interface and UTF-16 inside.
#pragma once

#include <map>
#include <string>
#include <vector>

namespace ldw {

// One rule: whole words `from` (case-insensitive, ё = е; several words match across spaces or one hyphen) become
// `to`. Make rules with make_rule(), which cleans both fields, so a rule never carries a control character.
struct ReplacementRule {
    std::string from, to;
    bool enabled = true;
    bool operator==(const ReplacementRule & o) const { return from == o.from && to == o.to && enabled == o.enabled; }
};

ReplacementRule make_rule(const std::string & from, const std::string & to, bool enabled = true);
// A field as stored: tabs and line breaks become spaces (they would break the TSV), other C0/C1 controls and bidi
// overrides/isolates go, the ends are trimmed.
std::string clean_rule_field(const std::string & s);
// Both sides non-empty once cleaned.
bool rule_valid(const ReplacementRule & r);
// TSV: `from<TAB>to` per line; `#` starts a comment; a third column `off` disables the rule. Lines without a tab, or
// with an empty side, are skipped. A UTF-8 BOM and CRLF line ends are tolerated.
std::vector<ReplacementRule> parse_rules_tsv(const std::string & utf8);
// The same format back, "\n" line ends.
std::string rules_tsv(const std::vector<ReplacementRule> & rules);
// A TSV file read and parsed (empty when it cannot be read).
std::vector<ReplacementRule> load_rules_file(const std::wstring & path);

// The replacement table, compiled: built-in rules overridden by the user's (a user rule for the same words wins, even
// one switched off: it switches the built-in one off).
class Replacements {
public:
    Replacements(const std::vector<ReplacementRule> & builtin = {}, const std::vector<ReplacementRule> & user = {});
    std::string apply(const std::string & text) const;
    bool empty() const { return count_ == 0; }
    int count() const { return count_; }

private:
    struct Entry {
        std::vector<std::wstring> words;  // keys: lowercase, ё read as е
        std::wstring to;
    };
    std::map<std::wstring, std::vector<Entry>> entries_;  // first word -> entries, most words first
    int count_ = 0;
};

// Filler removal (off by default): fillers only where they carry nothing — at the start of a sentence («Ну, короче,
// я думаю» -> «Я думаю»), immediate repeats of a Russian word («я я думаю» -> «я думаю»), and hesitation sounds
// («э», «ээ», "um") anywhere. A filler word in the middle of a sentence is never removed.
struct FillerRemoval {
    // Removed at the start of a sentence (one or more words each).
    std::vector<std::string> leading = default_leading();
    // Removed anywhere.
    std::vector<std::string> hesitations = default_hesitations();

    static const std::vector<std::string> & default_leading();
    static const std::vector<std::string> & default_hesitations();
    std::string apply(const std::string & text) const;
};

// Replacements, then filler removal when `fillers_on`.
struct TextCleanup {
    Replacements replacements;
    bool fillers_on = false;
    FillerRemoval fillers;

    std::string apply(const std::string & text) const;
    bool identity() const { return replacements.empty() && !fillers_on; }
};

// Built-in tables, embedded in the exe as RCDATA (IDR_REPL_RU, IDR_REPL_RU_COMMON); empty when the resource is missing.
// Unambiguous IT terms (on by default):
const std::vector<ReplacementRule> & builtin_rules();
// Terms whose spoken form is also an ordinary word, a first name or an English word («Питон», «Кафка»; off by default):
const std::vector<ReplacementRule> & builtin_common_rules();

// The settings behind a TextCleanup, as the app stores them.
struct CleanupSettings {
    bool builtin = true;
    bool builtin_common = false;  // only together with `builtin`
    bool fillers = false;
    std::vector<std::string> leading = FillerRemoval::default_leading();
    std::vector<std::string> hesitations = FillerRemoval::default_hesitations();

    TextCleanup make(const std::vector<ReplacementRule> & user_rules) const;
    // The same with given tables instead of the embedded ones (tests).
    TextCleanup make(const std::vector<ReplacementRule> & user_rules, const std::vector<ReplacementRule> & builtin_table,
                     const std::vector<ReplacementRule> & common_table) const;
};

// The command line's cleanup: the unambiguous built-in table only, whatever the app is set to (no user rules, no
// common-word terms, no filler removal), so `asr` output does not depend on the app's settings.
TextCleanup command_line_cleanup();

}  // namespace ldw
