// "Who said what" for a transcribed file: the diarizer says who spoke when (speaker turns, no text), offline GigaAM
// says which word was said when; each word goes to a voice, and consecutive words of one voice become one replica
// ("A: ...").
//
// Port of Speakers.swift (SpeakerAttribution, LiveDictateLogic) from Live Dictate for macOS
// (https://github.com/amx-community/live-dictate, MIT). Pure: no engine, no UI.
//
// 1. Overlap. A word goes to the voice whose turns overlap the word's interval the longest (summed over that voice's
//    turns); a tie goes to the voice that appeared first. A zero-length word counts as `point_word` seconds long.
// 2. Outside every turn: inside a sentence (the previous word does not end one) and at most `max_inner_pause` after
//    it, the word stays with the previous word's voice; otherwise it goes to a turn that starts within
//    `next_turn_window` after it, else to the nearest turn.
// 3. Sentence tail. When the voice changes at most `tail_max_words` words (within `tail_max_seconds`) after a sentence
//    end of the same voice, those words go to the new voice (word times drift).
// 4. A run of another voice shorter than `min_interjection` between two runs of one voice joins them.
// 5. Consecutive words of one voice are one replica; speakers are labelled A, B, ... in order of first appearance.
#pragma once

#include "cleanup.h"

#include <optional>
#include <string>
#include <vector>

namespace ldw {

// One turn of one voice from the diarizer (voice ids "speaker_0" ... "speaker_7"); turns of different voices may overlap.
struct SpeakerTurn {
    double start = 0, end = 0;  // seconds
    std::string voice;
    float confidence = 1;
};

// A recognized word with its time in the file.
struct TimedWord {
    double start = 0, end = 0;  // seconds
    std::string text;
};

// Consecutive words of one speaker. `speaker` is "A", "B", ... ("" when the diarizer gave no turns at all); `voice` is
// the diarizer's id behind it.
struct Replica {
    std::string speaker, voice;
    double start = 0, end = 0;
    std::string text;
    bool operator==(const Replica & o) const {
        return speaker == o.speaker && voice == o.voice && start == o.start && end == o.end && text == o.text;
    }
};

struct SpeakerTranscript {
    std::vector<Replica> replicas;
    std::vector<std::string> speakers;  // labels in order of first appearance; empty without turns

    // One line per replica: "[mm:ss] A: text" ("[h:mm:ss]" from an hour on); without a speaker "[mm:ss] text".
    std::string text() const;
    // "mm:ss", or "h:mm:ss" from one hour on (seconds rounded down).
    static std::string clock(double seconds);
};

struct SpeakerOptions {
    double min_interjection = 0.3;
    double max_inner_pause = 1.0;
    double next_turn_window = 1.0;
    int tail_max_words = 2;
    double tail_max_seconds = 1.2;
    double point_word = 0.02;
};

// The voice of each word (nullopt for every word when there are no turns).
std::vector<std::optional<std::string>> speaker_voices(const std::vector<TimedWord> & words,
                                                       const std::vector<SpeakerTurn> & turns,
                                                       const SpeakerOptions & options = {});
SpeakerTranscript attribute_speakers(const std::vector<TimedWord> & words, const std::vector<SpeakerTurn> & turns,
                                     const SpeakerOptions & options = {});
// 0 -> A, 25 -> Z, 26 -> AA.
std::string speaker_name(int index);
// GigaAM e2e words carry their punctuation ("дела?"); a raw-head word never ends a sentence. An empty word does.
bool ends_sentence(const std::string & word);
// Replicas' text through `cleanup`; a replica left empty goes.
SpeakerTranscript cleaned(const SpeakerTranscript & t, const TextCleanup & cleanup);

}  // namespace ldw
