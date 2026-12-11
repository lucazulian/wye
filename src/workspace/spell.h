// workspace/spell: spell checking of prose in comments, strings and text files.
//
//   SpellDict    a set of words read from word lists (one word per line, as
//                /usr/share/dict/words) or Hunspell .dic files (a count, then
//                "word/FLAGS" lines) with the affix rules of their .aff; case does not
//                matter, in any script with capitals (Latin, Greek, Cyrillic)
//   spell_words  the words of a text worth checking, with where they are
//   spell_known  whether a word is in the dictionary: as written, made by an affix rule
//                ("gatti" from "gatto/O"), after an elided article ("l'albero"), or, unless
//                turned off, with a common English ending ("files", "parsed")
//   spell_suggest the words within two edits of a misspelled one
//
// Headless and without state outside the dictionary. The files read are the person's or the
// project's: anything that is not a word or a rule is skipped, never trusted.
#ifndef WYE_SPELL_H
#define WYE_SPELL_H

#include "base/arena.h"
#include "base/str.h"

typedef struct SpellDict SpellDict;

// A dictionary that knows only the words every program uses ("args", "struct", "json"...)
// and English contractions.
SpellDict *spell_new(void);
void spell_free(SpellDict *dict);
// Adds the words of a list or a .dic file; returns how many were new. Lines that are a number,
// start with '#', or hold no letter are skipped; "/FLAGS" and anything after a tab or a space
// are dropped. Words longer than 64 bytes are left out.
u32 spell_add_list(SpellDict *dict, Str text);
// Adds the words of a Hunspell .dic with the rules of its .aff: the prefixes and suffixes
// (PFX, SFX, with their conditions and cross products), FLAG (char, long, num, UTF-8), AF
// aliases, NEEDAFFIX, FORBIDDENWORD and ONLYINCOMPOUND (the word is left out, compounds are
// not made). Files in ISO8859-1 or ISO8859-15 (SET) are read as such; other encodings than
// UTF-8 are not. Returns how many words were new. An empty aff is spell_add_list.
u32 spell_add_hunspell(SpellDict *dict, Str dic, Str aff);
// Adds one word; false when it is no word or was known.
bool spell_add_word(SpellDict *dict, Str word);
u32 spell_count(const SpellDict *dict);
// Whether the common English endings and prefixes are tried on a word the dictionary does
// not have ("files" from "file"). On by default; a dictionary of another language with its
// .aff does not need them, and they let some of its misspellings through.
void spell_set_english_endings(SpellDict *dict, bool on);
// The word in any case, made by an affix rule, after an elision of up to seven letters
// ("l'", "dell'", "qu'"), or with an English ending taken off.
bool spell_known(const SpellDict *dict, Str word);

typedef struct SpellWord {
    u32 start, end; // bytes of the text given
} SpellWord;
// The words of a text worth checking, in order, at most cap. A word is a run of letters (any
// non-ASCII letter included) with apostrophes inside. In prose, a run of non-blanks that looks
// like code is skipped whole: a path, an address, a file name, snake_case or camelCase, a word
// next to digits. With names, the text is a name of code: split at '_', digits and the change
// from lower to upper case ("parseHTTPHeader": parse, HTTP, Header). Words of fewer than three
// letters and words in capitals only are never checked.
u32 spell_words(Str text, bool names, SpellWord *out, u32 cap);

// The known words closest to a misspelled one, at most max, the closest first: those within
// two edits (a letter added, removed, changed, or two swapped), in the case of the word given
// (all capitals, a capital first, or as in the dictionary).
u32 spell_suggest(const SpellDict *dict, Str word, Arena *arena, Str *out, u32 max);

#endif
