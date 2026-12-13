// Port of Speakers.swift (SpeakerAttribution) from Live Dictate for macOS
// (https://github.com/amx-community/live-dictate, MIT). See speakers.h for the rules.
#include "speakers.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <tuple>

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

// Unicode White_Space (Swift's whitespacesAndNewlines).
bool is_space(wchar_t c) {
    return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) ||
           c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}

std::wstring trim(const std::wstring & s) {
    size_t a = 0, b = s.size();
    while (a < b && is_space(s[a])) ++a;
    while (b > a && is_space(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::string trim_utf8(const std::string & s) {
    return to_utf8(trim(to_wide(s)));
}

using Voices = std::vector<std::optional<std::string>>;

// Index of the first turn with start >= t (turns sorted by start).
size_t first_index(const std::vector<SpeakerTurn> & turns, double t) {
    size_t lo = 0, hi = turns.size();
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (turns[mid].start < t) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

// A turn that starts within `next_window` after `t`, else the turn nearest to `t`.
std::string nearest_voice(const std::vector<SpeakerTurn> & turns, double t, double next_window) {
    const size_t next = first_index(turns, t);
    if (next < turns.size() && turns[next].start - t <= next_window) return turns[next].voice;
    std::string best = turns[0].voice;
    double best_distance = std::numeric_limits<double>::infinity();
    for (const auto & turn : turns) {
        const double d = t < turn.start ? turn.start - t : (t > turn.end ? t - turn.end : 0);
        if (d < best_distance) {
            best = turn.voice;
            best_distance = d;
        }
    }
    return best;
}

// Step 3: a new speaker's first words drifted to the end of the previous speaker's sentence go to the new speaker.
void snap_sentence_tails(const std::vector<TimedWord> & words, Voices & v, const SpeakerOptions & o) {
    if (words.size() < 2) return;
    for (size_t i = 1; i < words.size(); ++i) {
        if (v[i] == v[i - 1] || !v[i] || !v[i - 1]) continue;
        size_t k = i - 1;
        while (k > 0 && v[k - 1] == v[i - 1] && !ends_sentence(words[k - 1].text)) --k;
        // k == 0: the transcript's first words; there is no earlier sentence they could have drifted to the end of.
        const bool sentence_before = k > 0 && v[k - 1] == v[i - 1] && ends_sentence(words[k - 1].text);
        if (sentence_before && i - k <= (size_t) o.tail_max_words && words[i - 1].end - words[k].start <= o.tail_max_seconds)
            for (size_t j = k; j < i; ++j) v[j] = v[i];
    }
}

// Maximal ranges [first, second) of equal voices.
std::vector<std::pair<size_t, size_t>> runs(const Voices & v) {
    std::vector<std::pair<size_t, size_t>> out;
    if (v.empty()) return out;
    size_t start = 0;
    for (size_t i = 1; i < v.size(); ++i) {
        if (v[i] != v[start]) {
            out.push_back({start, i});
            start = i;
        }
    }
    out.push_back({start, v.size()});
    return out;
}

// Step 4. Repeats until nothing changes: joining two runs can make a neighbouring short run an interjection too.
void absorb_interjections(const std::vector<TimedWord> & words, Voices & v, const SpeakerOptions & o) {
    bool changed = true;
    while (changed) {
        changed = false;
        const auto r = runs(v);
        for (size_t x = 1; x + 1 < r.size(); ++x) {
            const auto & before = r[x - 1];
            const auto & run = r[x];
            const auto & after = r[x + 1];
            if (v[before.first] != v[after.first] || !(words[run.second - 1].end - words[run.first].start < o.min_interjection))
                continue;
            for (size_t j = run.first; j < run.second; ++j) v[j] = v[before.first];
            changed = true;
            break;  // the runs changed: compute them again
        }
    }
}

std::string join(const std::vector<TimedWord> & words, size_t from, size_t to) {
    std::string out;
    for (size_t i = from; i < to; ++i) {
        const std::string w = trim_utf8(words[i].text);
        if (w.empty()) continue;
        if (!out.empty()) out += ' ';
        out += w;
    }
    return out;
}

}  // namespace

bool ends_sentence(const std::string & word) {
    const std::wstring w = trim(to_wide(word));
    if (w.empty()) return true;
    const wchar_t last = w.back();
    return last == L'.' || last == L'?' || last == L'!' || last == L'…';
}

std::string speaker_name(int index) {
    int i = index;
    std::string s;
    for (;;) {
        s.insert(s.begin(), (char) ('A' + i % 26));
        i = i / 26 - 1;
        if (i < 0) return s;
    }
}

std::string SpeakerTranscript::clock(double seconds) {
    const long long s = (long long) std::floor(std::max(0.0, seconds));
    const long long h = s / 3600, m = (s % 3600) / 60, sec = s % 60;
    char buf[64];
    if (h > 0) snprintf(buf, sizeof(buf), "%lld:%02lld:%02lld", h, m, sec);
    else snprintf(buf, sizeof(buf), "%02lld:%02lld", m, sec);
    return buf;
}

std::string SpeakerTranscript::text() const {
    std::string out;
    for (size_t i = 0; i < replicas.size(); ++i) {
        const Replica & r = replicas[i];
        if (i) out += '\n';
        out += "[" + clock(r.start) + "] " + (r.speaker.empty() ? "" : r.speaker + ": ") + r.text;
    }
    return out;
}

std::vector<std::optional<std::string>> speaker_voices(const std::vector<TimedWord> & words,
                                                       const std::vector<SpeakerTurn> & all_turns,
                                                       const SpeakerOptions & o) {
    std::vector<SpeakerTurn> turns;
    for (const auto & t : all_turns)
        if (t.end > t.start) turns.push_back(t);
    std::stable_sort(turns.begin(), turns.end(), [](const SpeakerTurn & a, const SpeakerTurn & b) {
        return std::tie(a.start, a.end) < std::tie(b.start, b.end);
    });
    if (turns.empty()) return Voices(words.size());
    // Order of first appearance breaks ties.
    std::map<std::string, size_t> rank;
    for (const auto & t : turns)
        if (!rank.count(t.voice)) {
            const size_t next = rank.size();
            rank[t.voice] = next;
        }
    // max_end[j] = the latest end among turns[0..j]: scanning back from the last turn that starts before a word ends,
    // stop once nothing earlier can still overlap it.
    std::vector<double> max_end;
    max_end.reserve(turns.size());
    for (const auto & t : turns) max_end.push_back(std::max(max_end.empty() ? -std::numeric_limits<double>::infinity() : max_end.back(), t.end));

    Voices out;
    out.reserve(words.size());
    for (size_t i = 0; i < words.size(); ++i) {
        const TimedWord & w = words[i];
        const double s = w.start;
        const double e = w.end > w.start ? w.end : w.start + o.point_word;
        std::map<std::string, double> acc;
        for (long long j = (long long) first_index(turns, e) - 1; j >= 0 && max_end[(size_t) j] > s; --j) {
            const double ov = std::min(e, turns[(size_t) j].end) - std::max(s, turns[(size_t) j].start);
            if (ov > 0) acc[turns[(size_t) j].voice] += ov;
        }
        if (!acc.empty()) {
            const std::string * best = nullptr;
            double best_value = 0;
            for (const auto & kv : acc) {
                if (!best || kv.second > best_value || (kv.second == best_value && rank[kv.first] < rank[*best])) {
                    best = &kv.first;
                    best_value = kv.second;
                }
            }
            out.push_back(*best);
            continue;
        }
        if (i > 0 && out[i - 1] && !ends_sentence(words[i - 1].text) && s - words[i - 1].end <= o.max_inner_pause) {
            out.push_back(out[i - 1]);
            continue;
        }
        out.push_back(nearest_voice(turns, (s + e) / 2, o.next_turn_window));
    }
    snap_sentence_tails(words, out, o);
    absorb_interjections(words, out, o);
    return out;
}

SpeakerTranscript attribute_speakers(const std::vector<TimedWord> & all_words, const std::vector<SpeakerTurn> & turns,
                                     const SpeakerOptions & o) {
    std::vector<TimedWord> words;
    for (const auto & w : all_words)
        if (!trim_utf8(w.text).empty()) words.push_back(w);
    SpeakerTranscript t;
    if (words.empty()) return t;
    const Voices voices = speaker_voices(words, turns, o);
    std::map<std::string, std::string> labels;
    std::vector<std::string> order;
    for (const auto & v : voices) {
        if (!v || labels.count(*v)) continue;
        labels[*v] = speaker_name((int) order.size());
        order.push_back(*v);
    }
    size_t start = 0;
    for (size_t i = 1; i <= words.size(); ++i) {
        if (i < words.size() && voices[i] == voices[start]) continue;
        const std::string voice = voices[start].value_or("");
        auto it = labels.find(voice);
        t.replicas.push_back(Replica{it == labels.end() ? "" : it->second, voice, words[start].start, words[i - 1].end,
                                     join(words, start, i)});
        start = i;
    }
    for (const auto & v : order) t.speakers.push_back(labels[v]);
    return t;
}

SpeakerTranscript cleaned(const SpeakerTranscript & t, const TextCleanup & cleanup) {
    if (cleanup.identity()) return t;
    SpeakerTranscript out;
    out.speakers = t.speakers;
    for (const auto & r : t.replicas) {
        Replica c = r;
        c.text = cleanup.apply(r.text);
        if (!trim_utf8(c.text).empty()) out.replicas.push_back(std::move(c));
    }
    return out;
}

}  // namespace ldw
