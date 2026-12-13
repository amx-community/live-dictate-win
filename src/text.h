// Text files for Read Aloud and the sentence splitter.
#pragma once

#include <string>
#include <vector>

namespace ldw {

// UTF-8 (with or without BOM) or UTF-16 with a BOM; a file that is not valid UTF-8 is read in the system ANSI code
// page (Notepad's "ANSI", e.g. windows-1251). Returns UTF-8.
bool read_text_file(const std::wstring & path, std::string & text, std::string & error);

struct Piece {
    std::string text;  // UTF-8
    int pause_ms = 0;  // silence after it
};

// Sentences: ends at . ! ? … (and runs of them), at line breaks between paragraphs; hard-wrapped lines are joined.
// A sentence over `max_chars` characters is cut at its last , ; : — under the cap, else at a space.
// Pauses: 500 ms after a sentence or a line, 150 ms after a cut at a clause mark, 900 ms after a paragraph.
std::vector<Piece> split_sentences(const std::string & utf8, size_t max_chars = 300);

}  // namespace ldw
